#include "CellInterest.hpp"
#include "CellOpening.hpp"
#include "FrameProfiler.hpp"
#include "ObservationSink.hpp"
#include "PortalApproach.hpp"
#include "ProjectWorlds.hpp"
#include "ShardClients.hpp"
#include "ViewerRegion.hpp"

#include <engine/assets/Bundle.hpp>
#include <engine/assets/ChunkStore.hpp>
#include <engine/assets/Grant.hpp>
#include <engine/assets/Signature.hpp>
#include <engine/control/DataScriptPackage.hpp>
#include <engine/control/Surface.hpp>
#include <engine/core/BenchmarkReport.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Flags.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Paths.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/datastore/Sqlite.hpp>
#include <engine/delivery/Relay.hpp>
#include <engine/delivery/Validation.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/game/CollisionContent.hpp>
#include <engine/game/Content.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/LimbPose.hpp>
#include <engine/game/PlanetContent.hpp>
#include <engine/game/Play.hpp>
#include <engine/game/PlayerAccount.hpp>
#include <engine/game/PortalSession.hpp>
#include <engine/game/Project.hpp>
#include <engine/game/RootMotion.hpp>
#include <engine/game/SoundLengths.hpp>
#include <engine/game/TeleportFollow.hpp>
#include <engine/game/TextChat.hpp>
#include <engine/game/ToolActivation.hpp>
#include <engine/game/ViewerLocale.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Services.hpp>
#include <engine/inputactions/World.hpp>
#include <engine/net/ConditionOptions.hpp>
#include <engine/net/Endpoint.hpp>
#include <engine/net/PageTransport.hpp>
#include <engine/orchestration/Join.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/parallel/Settings.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/Query.hpp>
#include <engine/physics/Ragdolls.hpp>
#include <engine/physics/WorkBudget.hpp>
#include <engine/replication/Defaults.hpp>
#include <engine/replication/Priority.hpp>
#include <engine/replication/SnapshotBuffer.hpp>
#include <engine/scene/Awake.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Localization.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Sounds.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/ToolActivation.hpp>
#include <engine/scene/environment/WeatherClock.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/scene/streaming/ShardBirths.hpp>
#include <engine/scene/streaming/ShardCrossing.hpp>
#include <engine/scene/streaming/ShardPassenger.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>
#include <engine/script/Clock.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/DataScriptPackageTransaction.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/PlayerGui.hpp>
#include <engine/script/PortalObservation.hpp>
#include <engine/script/RemoteEvent.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/TeleportRequest.hpp>
#include <engine/script/TextChatService.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/weather/Clock.hpp>
#include <engine/world/DataStore.hpp>
#include <engine/world/Lifecycle.hpp>
#include <engine/world/PortalTrace.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cctype>
#include <cdn/Origin.hpp>
#include <cdn/Service.hpp>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <network/SessionKey.hpp>
#include <optional>
#include <server/ContentRelay.hpp>
#include <server/PortalJournal.hpp>
#include <server/Server.hpp>
#include <server/Settings.hpp>
#include <server/Simulation.hpp>
#include <server/TestHooks.hpp>
#include <span>
#include <thread>

namespace server {

	namespace {
		// A client by the number `TerrainInterest` knows it by, and one that stands for all who
		// have no player.
		//@{
		uint64_t TerrainViewerOf(engine::replication::ClientId client) {
			return uint64_t(client.Generation) << 32 | client.Index;
		}
		constexpr uint64_t TERRAIN_VISITOR = 0xFFFF'FFFF'FFFF'FFFFull;
		//@}

		std::filesystem::path PortalJournalPath(const Options &settings, engine::core::Name world) {
			const std::string_view name = world.Text();
			const auto digest =
				engine::assets::Hasher::Of(std::as_bytes(std::span(name.data(), name.size())));
			return settings.DataStoreRoot / engine::world::Describe(settings.DataStoreEnvironment) /
				   "portal-journals" / (digest.ToHex() + ".journal");
		}

		// Writes one `core::Metrics` snapshot to the log.
		//
		// **The whole reason `Metrics` grew a read side.** Everything below L11
		// counted things into that sink and the only reader in the tree was the
		// client's F5 overlay, which a headless host does not have - so a
		// server's own numbers went in and were thrown away at exit.
		// `docs/retired/ARCH_REVIEW.md` §G2.
		//
		// One line per metric, and nothing at all when the sink is empty: a
		// heading over no rows is a report that looks like a fault.
		//
		// **A snapshot rather than a drain**, so the periodic report and the
		// shutdown report do not take each other's numbers, and so the values
		// are run totals a reader can subtract rather than a window whose
		// length depends on when somebody looked. The one exception is the
		// client's overlay, which drains because it wants a per-frame rate.
		void ReportMetrics(std::string_view when) {
			const engine::core::MetricsSnapshot taken = engine::core::Metrics::Snapshot();
			if (taken.Counters.empty() && taken.Gauges.empty() && taken.Histograms.empty()) {
				return;
			}

			ENGINE_INFO(
				"metrics ({}): {} counter(s), {} gauge(s), {} histogram(s)",
				when,
				taken.Counters.size(),
				taken.Gauges.size(),
				taken.Histograms.size()
			);

			for (const engine::core::Counter &counter : taken.Counters) {
				if (counter.IsTime) {
					// Nanoseconds in, milliseconds out. The unit travels with
					// the counter so that a reader never has to guess it from a
					// name - which is what `Counter::IsTime` is for.
					ENGINE_INFO(
						"  {} · {:.3f} ms over {} call(s)",
						counter.Name.Text(),
						counter.Value / 1e6,
						counter.Samples
					);
				} else {
					ENGINE_INFO(
						"  {} · {:.0f} over {} call(s)", counter.Name.Text(), counter.Value, counter.Samples
					);
				}
			}

			for (const engine::core::Gauge &gauge : taken.Gauges) {
				ENGINE_INFO("  {} · {:.3f} (set {} time(s))", gauge.Name.Text(), gauge.Value, gauge.Writes);
			}

			for (const engine::core::Histogram &shape : taken.Histograms) {
				const double scale = shape.IsTime ? 1e6 : 1.0;
				const char *unit = shape.IsTime ? " ms" : "";
				ENGINE_INFO(
					"  {} · {} sample(s) · p50 {:.3f}{} · p95 {:.3f}{} · p99 {:.3f}{} · max {:.3f}{}",
					shape.Name.Text(),
					shape.Samples,
					shape.P50 / scale,
					unit,
					shape.P95 / scale,
					unit,
					shape.P99 / scale,
					unit,
					shape.Maximum / scale,
					unit
				);
			}
		}
	}

	namespace {
		// Parses an exact-length hexadecimal value into `out`.
		bool ParseHex(std::string_view text, std::span<std::byte> out) {
			if (text.size() != out.size() * 2) {
				return false;
			}
			for (size_t index = 0; index < out.size(); index++) {
				const std::string byte(text.substr(index * 2, 2));
				char *end = nullptr;
				const long value = std::strtol(byte.c_str(), &end, 16);
				if (end != byte.c_str() + 2) {
					return false;
				}
				out[index] = static_cast<std::byte>(value);
			}
			return true;
		}

		// Turns one `--content-sources` entry into a source.
		//
		// **The client's spelling, on purpose.** `NAME=LOCATION` names the entry
		// and `dir:` marks a published tree; anything else is an address. A name
		// is what a log line and an operator's configuration refer to, which is
		// AGENTS.md rule 4 - so an entry that gives none is named after the
		// location it came from rather than after its position in the list.
		// Wall time, in whole seconds.
		//
		// **A grant is checked against wall time because whoever checks it uses
		// wall time.** `cdn`'s own main says the same in as many words: the origin
		// on the other side of a relay is a different process and possibly a
		// different machine, and a steady clock's epoch is neither.
		// How long a relay's own upstream grant is good for.
		//
		// Longer than a client's, because it is reissued only when this process
		// restarts and a relay that stopped being admitted mid-session would look
		// exactly like an origin that went down.
		constexpr uint64_t RELAY_GRANT_SECONDS = 24 * 60 * 60;

		// How long a join waits for its client to ask for a player.
		constexpr double PLAYER_WAIT_SECONDS = 1.0;

		// How long somebody who is here already has to be silent before a new
		// connection with the same key takes their place, and the packets that may
		// still be under way from the old one. A live client sends several a tick.
		constexpr double RETURNING_SECONDS = 1.0;
		constexpr uint64_t RETURNING_STRAYS = 4;

		// The session a relay's own grant is issued under.
		//
		// **Not zero, because zero is not a session** - `GrantScope::IsValid`
		// refuses it, so a grant issued under it is never minted at all and the
		// upstream refuses every bundle with nothing anywhere saying why. And
		// not a small number either: a client's is `ClientId::Index + 1`, and
		// this fetch is this process's own rather than any player's.
		constexpr uint64_t RELAY_SESSION = ~uint64_t{0};

		uint64_t WallSeconds() {
			using namespace std::chrono;
			return static_cast<uint64_t>(
				duration_cast<seconds>(system_clock::now().time_since_epoch()).count()
			);
		}

		engine::delivery::Source ParseContentSource(const std::string &entry) {
			std::string_view text(entry);
			std::string name;

			if (const size_t equals = text.find('='); equals != std::string_view::npos && equals > 0) {
				// A `dir:` prefix carries a colon and a Windows path carries a
				// backslash, so the half in front of the `=` is only read as a name
				// when it holds neither - otherwise `C:\\store` would be a name.
				const std::string_view head = text.substr(0, equals);
				if (head.find('/') == std::string_view::npos && head.find('\\') == std::string_view::npos &&
					head.find(':') == std::string_view::npos) {
					name = std::string(head);
					text = text.substr(equals + 1);
				}
			}

			const bool directory = text.starts_with("dir:");
			engine::delivery::Source source;
			source.Name = name.empty() ? std::string(text) : name;
			source.Kind =
				directory ? engine::delivery::SourceKind::Directory : engine::delivery::SourceKind::Http;
			source.Location = directory ? std::string(text.substr(4)) : std::string(text);
			source.Enabled = true;
			// **Read, because a server relays and never publishes on a client's
			// behalf.** A write origin is invisible to a fetch, which is exactly
			// what this list is for - see `delivery::SourceRole`.
			source.Role = engine::delivery::SourceRole::Read;
			return source;
		}

		std::optional<std::string> PublicContentEndpoint(std::string_view host, uint16_t port) {
			if (host.empty() || port == 0) {
				return std::nullopt;
			}
			std::string text;
			if (host.find(':') == std::string_view::npos) {
				text = std::string(host) + ":" + std::to_string(port);
			} else {
				text = "[" + std::string(host) + "]:" + std::to_string(port);
			}
			const std::optional<engine::net::Endpoint> endpoint = engine::net::Endpoint::Parse(text);
			if (!endpoint ||
				std::all_of(endpoint->Address.begin(), endpoint->Address.end(), [](std::byte part) {
					return part == std::byte{0};
				})) {
				return std::nullopt;
			}
			return endpoint->Text();
		}
	}

	const char *Describe(ContentMode mode) {
		switch (mode) {
		case ContentMode::Relay:
			return "relay";
		case ContentMode::Redirect:
			return "redirect";
		}
		return "unknown";
	}

	std::optional<ContentMode> ContentModeOf(std::string_view text) {
		if (text == "relay") {
			return ContentMode::Relay;
		}
		if (text == "redirect") {
			return ContentMode::Redirect;
		}
		return std::nullopt;
	}

	WorldProcessPlan PlanWorldProcesses(uint32_t worlds, uint32_t physicalCores, uint32_t requested) {
		WorldProcessPlan plan;
		if (worlds == 0) {
			plan.LocalWorlds = 0;
			return plan;
		}
		if (worlds == 1 || physicalCores <= 1 || requested == 1) {
			plan.LocalWorlds = worlds;
			return plan;
		}

		const uint32_t wantedProcesses = requested == 0 ? physicalCores : requested;
		plan.RemoteHosts = std::min({wantedProcesses - 1u, physicalCores - 1u, worlds});
		plan.Processes = 1u + plan.RemoteHosts;
		plan.LocalWorlds = 0;
		return plan;
	}

	std::filesystem::path ProcessOutputPath(const std::filesystem::path &path, uint32_t index) {
		if (path.empty() || index == 0) {
			return path;
		}
		return path.parent_path() /
			   (path.stem().string() + ".process" + std::to_string(index) + path.extension().string());
	}

	namespace {
		// Read between ticks by the loop, written by Stop from anywhere.
		std::atomic<bool> StopRequested{false};

		// The primary world's name.
		//
		// A name rather than an index, because that is what a bus envelope, a
		// snapshot and a supervisor all carry. An index means something
		// different in every process that reads it.
		constexpr const char *PRIMARY = "server.world";

		std::string WorldName(uint32_t index) {
			return index == 0 ? std::string(PRIMARY) : std::string(PRIMARY) + "." + std::to_string(index);
		}

		// The one topic every chattering world uses.
		constexpr const char *CHATTER_TOPIC = "placeholder.chatter";

		// This executable, for spawning hosts of itself.
		//
		// From the platform rather than from `argv[0]`, so a server started through a
		// shell alias or a symlink still finds itself, and so does a download that was
		// given another name.
		std::filesystem::path ThisProgram() {
			return engine::core::Paths::Executable();
		}

		bool ReadFile(const std::filesystem::path &path, std::vector<std::byte> &bytes) {
			std::ifstream file(path, std::ios::binary | std::ios::ate);
			if (!file) {
				return false;
			}

			const auto size = static_cast<size_t>(file.tellg());
			bytes.resize(size);
			file.seekg(0);
			file.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(size));
			return static_cast<bool>(file);
		}

		bool WriteFile(const std::filesystem::path &path, std::span<const std::byte> bytes) {
			std::ofstream file(path, std::ios::binary | std::ios::trunc);
			if (!file) {
				return false;
			}
			file.write(
				reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size())
			);
			return static_cast<bool>(file);
		}
	}

	Server::Server() : Profiler(std::make_unique<FrameProfiler>()) {}

	// Out of line so CDN types remain incomplete in the public header.
	Server::~Server() {
		HostExchange.reset();
		PlayerPresentations.clear();
		StopPresentationProducer();
		ContentShapes.reset();
		ContentRootMotion.reset();
		ContentSoundLengths.reset();
		ContentPlanetMaps.reset();
		ContentLink.reset();
		ContentService.reset();
		ContentOrigin.reset();
		ContentGrantSecret.reset();
		ReplicationObservationControlHook.Close();
		NetworkControlHook.Close();
		FactoryPackageControlHook.Close();
		FactoryCameraRenderingControlHook.Close();
		FactoryPhysicsControlHook.Close();
		FactorySceneControlHook.Close();
		FactoryLifecycleControlHook.Close();
		ProductControlHook.Close();
		for (auto hook = BuiltinControlHooks.rbegin(); hook != BuiltinControlHooks.rend(); ++hook)
			hook->Close();
		BuiltinControlHooks.clear();
		// Runtime cleanup detaches hooks from its borrowed store.
		Runtimes.clear();
		DataFactory.reset();
		Driver_.reset();
		HostedProject.reset();
	}

	void Server::InstallCollisionShapes(engine::ecs::Store &store) {
		engine::game::RecordBuiltinCollisionShapes(store);
		if (ContentShapes) {
			engine::game::MergeCollisionShapes(store, *ContentShapes);
		}
		if (ContentRootMotion) {
			engine::game::MergeRootMotionClips(store, *ContentRootMotion);
		}
		if (ContentPlanetMaps) {
			engine::scene::MergePlanetMaps(store, *ContentPlanetMaps);
		}
		engine::scene::PublishSoundLengths(store, HeldSoundLengths());
	}

	engine::scene::SoundLengths &Server::HeldSoundLengths() {
		if (!ContentSoundLengths) {
			ContentSoundLengths = std::make_unique<engine::scene::SoundLengths>();
		}
		return *ContentSoundLengths;
	}

	void Server::PrepareFactoryWorld(engine::ecs::Store &store, engine::ecs::Scheduler &scheduler) {
		RegisterServerDiagnostics(scheduler);
		PrepareSimulation(store, scheduler, Settings.PhysicsTickRate, Settings.CellSpill);
		InstallCollisionShapes(store);
		engine::scene::InstallServices(store);
		engine::gui::InstallGuiServices(store);
	}

	bool Server::PrepareLateWorlds() {
		// Later worlds and package VMs must not register types after Seal. The
		// bootstrap runs no source and releases its VM before its store.
		engine::scene::RegisterSceneClasses();
		engine::effects::RegisterEffectClasses();
		engine::inputactions::RegisterInputActionClasses();
		engine::vegetation::RegisterVegetationClasses();
		(void)engine::script::ScriptClass();
		engine::world::WorldSettings bootstrap;
		bootstrap.Name = engine::core::Name("server.bootstrap");
		bootstrap.TickRate = Settings.TickRate;
		const engine::world::WorldId world = Worlds().Create(bootstrap);
		bool ready = false;
		if (!world.IsValid() ||
			Worlds().Enter(
				world,
				[&](engine::ecs::Store &store, engine::ecs::Scheduler &systems) {
					PrepareFactoryWorld(store, systems);
					engine::script::RuntimeLimits limits;
					limits.Role = engine::script::HostRole::OfServer();
					ready =
						engine::script::MakeRuntime(store, engine::script::Language::Luau, limits) != nullptr;
				}
			) != engine::world::WorldStatus::Ok ||
			!ready || Worlds().Destroy(world) != engine::world::WorldStatus::Ok) {
			ENGINE_ERROR("server could not prepare storage for the worlds made after it starts");
			return false;
		}
		return true;
	}

	bool Server::BeginServingContent() {
		if (Settings.ContentStore.empty()) {
			return true;
		}

		auto store = engine::assets::ChunkStore::Open(Settings.ContentStore, false);
		if (!store) {
			ENGINE_ERROR("server: no content store at {}", Settings.ContentStore.string());
			ENGINE_ERROR(
				"server: publish one first - cdn --publish DIR --store {} --signing-key HEX",
				Settings.ContentStore.string()
			);
			return false;
		}

		engine::assets::SignatureBytes signature;
		auto manifest = store->ReadManifest(signature);
		if (!manifest) {
			ENGINE_ERROR("server: {} holds no manifest", Settings.ContentStore.string());
			return false;
		}

		// The grant secret is deployment-provided; this path must not invent one.
		std::array<std::byte, engine::assets::GrantKey::BYTES> secret{};
		if (Settings.ContentGrantKey.size() != secret.size() * 2) {
			ENGINE_ERROR(
				"server: --content-store needs --content-grant-key, {} hex characters", secret.size() * 2
			);
			ENGINE_ERROR(
				"server: the secret is the deployment's to supply - this engine has no "
				"cryptographic generator to invent one with"
			);
			return false;
		}
		if (!ParseHex(Settings.ContentGrantKey, secret)) {
			ENGINE_ERROR("server: --content-grant-key is not hex");
			return false;
		}

		auto key = engine::assets::GrantKey::FromSecret(secret);
		if (!key) {
			return false;
		}

		// Keep separate key objects for the issuing and origin roles.
		auto issuing = engine::assets::GrantKey::FromSecret(secret);
		if (!issuing) {
			return false;
		}
		ContentGrantSecret = std::make_unique<engine::assets::GrantKey>(std::move(*issuing));
		ContentOrigin = std::make_unique<cdn::Origin>(std::move(*key));

		auto mounted = cdn::ContentRoot::Mount(Settings.ContentStore);
		if (!mounted) {
			return false;
		}

		// **Here, because this is the last point that holds both the store and
		// the manifest.** The publication takes the manifest and the service
		// takes the store, so a bake after these two lines has nothing to read.
		//
		// The worlds already exist - `StartHosts` and the primary world are both
		// built above this - so the table is pushed into them below rather than
		// waited for. Nothing has ticked yet: `Running` is still false.
		ContentShapes = std::make_unique<engine::scene::CollisionShapes>();
		const size_t shapes = engine::game::AddCollisionShapesFrom(*ContentShapes, *store, *manifest);
		if (shapes != 0) {
			ENGINE_INFO("server: baked collision geometry for {} mesh(es)", shapes);
		}
		ContentRootMotion = std::make_unique<engine::scene::RootMotionClips>();
		const size_t roots = engine::game::AddRootMotionClipsFrom(*ContentRootMotion, *store, *manifest);
		if (roots != 0) {
			ENGINE_INFO("server: read root motion for {} animation(s)", roots);
		}
		const size_t sounds = engine::game::AddSoundLengthsFrom(HeldSoundLengths(), *store, *manifest);
		if (sounds != 0) {
			ENGINE_INFO("server: read the length of {} sound(s)", sounds);
		}
		ContentPlanetMaps = std::make_unique<engine::scene::PlanetMaps>();
		const size_t planets = engine::game::AddPlanetMapsFrom(*ContentPlanetMaps, *store, *manifest);
		if (planets != 0) {
			ENGINE_INFO("server: read {} map(s) of planets", planets);
		}
		if (!ContentOrigin->Publish(
				std::make_shared<const cdn::Publication>(*mounted, std::move(*manifest))
			)) {
			ENGINE_ERROR("server: could not publish the content store");
			return false;
		}

		cdn::ServiceSettings service;
		service.Port = Settings.ContentPort;
		ContentService = cdn::Serve(*ContentOrigin, std::move(*store), service);
		if (!ContentService) {
			ENGINE_ERROR("server: could not serve content on port {}", Settings.ContentPort);
			return false;
		}

		// **Into the worlds that were built before this ran.** A world created
		// after this point picks the table up from `InstallCollisionShapes`;
		// these were made during startup, above, when there was nothing to give
		// them. Without this a `--content-store` server's meshes would collide
		// as their bounds for the life of the process.
		for (const engine::world::WorldId id : Worlds().Worlds()) {
			if (Worlds().IsRemote(id)) {
				continue;
			}
			Worlds().Enter(id, [this](engine::ecs::Store &store) {
				engine::game::MergeCollisionShapes(store, *ContentShapes);
				engine::game::MergeRootMotionClips(store, *ContentRootMotion);
				engine::scene::MergePlanetMaps(store, *ContentPlanetMaps);
				engine::scene::PublishSoundLengths(store, *ContentSoundLengths);
			});
		}

		ENGINE_INFO(
			"server: serving content from {} on port {}",
			Settings.ContentStore.string(),
			ContentService->Local().Port
		);
		return true;
	}

	std::optional<std::vector<std::byte>>
	Server::IssueContentGrant(uint64_t session, uint64_t nowSeconds, uint64_t lifetimeSeconds) const {
		if (!ContentOrigin || !ContentGrantSecret) {
			return std::nullopt;
		}
		const std::shared_ptr<const cdn::Publication> published = ContentOrigin->Current();
		if (!published) {
			return std::nullopt;
		}

		engine::assets::GrantScope scope;
		scope.Session = session;
		for (const engine::assets::BundleEntry &bundle : published->Contents().Bundles()) {
			scope.Bundles.push_back(bundle.Root);
		}
		scope.ExpiresAtSeconds = nowSeconds + lifetimeSeconds;
		// What an operator will accept being billed for rather than a secrecy
		// bound - game content is not secret, it ships to everyone who plays.
		scope.ByteBudget = 1024ull * 1024ull * 1024ull;

		const auto grant = engine::assets::Grant::Issue(scope, *ContentGrantSecret);
		if (!grant) {
			return std::nullopt;
		}
		return grant->Encode();
	}

	const ContentRelayStatistics *Server::ContentRelayStats() const {
		return ContentLink ? &ContentLink->Stats() : nullptr;
	}

	std::vector<engine::delivery::Source> Server::ConfiguredContentSources() const {
		std::vector<engine::delivery::Source> sources;
		if (!ProjectContentStore.empty()) {
			sources.push_back(
				engine::delivery::Source{
					.Name = "project-assets",
					.Kind = engine::delivery::SourceKind::Directory,
					.Location = ProjectContentStore.string(),
					.Enabled = true,
					.Role = engine::delivery::SourceRole::Read,
				}
			);
		}
		for (const std::string &entry : Settings.ContentSources) {
			if (entry.empty()) {
				continue;
			}
			sources.push_back(ParseContentSource(entry));
		}

		if (Settings.ContentSources.empty() && !Settings.ContentStore.empty() &&
			Settings.ContentStore != ProjectContentStore) {
			// **One flag rather than two saying the same thing.** A server told to
			// serve a store is a server whose content source is that store, and
			// making an operator write it twice is two places to get it wrong.
			engine::delivery::Source own;
			own.Name = "server-store";
			own.Kind = engine::delivery::SourceKind::Directory;
			own.Location = Settings.ContentStore.string();
			own.Role = engine::delivery::SourceRole::Read;
			sources.push_back(std::move(own));
		}
		for (const engine::delivery::Source &hint : ProjectContentSources) {
			const bool shadowed = std::any_of(sources.begin(), sources.end(), [&](const auto &source) {
				return source.Name.size() == hint.Name.size() &&
					   std::equal(
						   source.Name.begin(),
						   source.Name.end(),
						   hint.Name.begin(),
						   [](unsigned char left, unsigned char right) {
							   return std::tolower(left) == std::tolower(right);
						   }
					   );
			});
			if (!shadowed) {
				sources.push_back(hint);
			}
		}
		return sources;
	}

	bool Server::BeginRelayingContent() {
		// **Said once at start-up, because the symptom says nothing at all.** A
		// client is told the publisher key at admission and fetches nothing until
		// it has one, so a server with content and no key leaves every client
		// sitting on "waiting for the server to name a publisher key" for the
		// length of the session - a session that joins the world, draws it, and
		// never loads an asset, with no error anywhere. This is `ContentRoot::
		// Mount`'s rule: report the misconfiguration where it was made rather than
		// as a silence somebody else has to explain.
		if (!ConfiguredContentSources().empty() && Settings.ContentPublisherKey.empty()) {
			ENGINE_WARN(
				"server: content is configured with no --content-publisher-key, so clients are told no "
				"publisher to trust and will fetch nothing"
			);
		}

		if (Settings.ContentDelivery != ContentMode::Relay) {
			ENGINE_INFO("server: content mode {}", Describe(Settings.ContentDelivery));
			// A grant covers the bundles of a publication this server has read, so
			// the key alone issues none and an origin refuses every bundle.
			const std::vector<engine::delivery::Source> named = ConfiguredContentSources();
			const bool namesOrigin = std::any_of(named.begin(), named.end(), [](const auto &source) {
				return source.Kind == engine::delivery::SourceKind::Http;
			});
			if (namesOrigin && !IssueContentGrant(RELAY_SESSION, WallSeconds()))
				ENGINE_WARN(
					"server: sending clients to an origin needs --content-store and --content-grant-key so "
					"this server can issue them a grant - bundles will be refused without one"
				);
			return true;
		}

		const std::vector<engine::delivery::Source> sources = ConfiguredContentSources();
		if (sources.empty()) {
			// Nothing was configured. Not a failure: a game whose content ships
			// inside its game file needs no origin at all, and building a relay
			// with nowhere to fetch from would refuse every route.
			return true;
		}

		engine::delivery::DeliverySettings settings;
		settings.Sources = sources;
		if (!Settings.ContentPublisherKey.empty()) {
			const auto key = engine::assets::PublicKey::FromHex(Settings.ContentPublisherKey);
			if (!key) {
				ENGINE_ERROR("server: --content-publisher-key is not 64 hex characters");
				return false;
			}
			settings.Publisher = *key;
		}

		std::unique_ptr<engine::delivery::RouteFetcher> fetcher =
			engine::delivery::MakeRouteFetcher(settings);
		if (!fetcher) {
			ENGINE_ERROR("server: content mode relay names no usable source");
			return false;
		}

		ContentLink = std::make_unique<ContentRelay>(std::move(fetcher));

		// **The grant this server presents to its own upstreams**, which is the
		// grant half a relay sits on: a client presents nothing because it
		// reaches no origin, and this process presents what it issued itself. A
		// `dir:` source admits nobody and needs none, which is why an absent grant
		// is not an error here.
		bool upstreamNeedsGrant = false;
		for (const engine::delivery::Source &source : sources) {
			upstreamNeedsGrant = upstreamNeedsGrant || source.Kind == engine::delivery::SourceKind::Http;
		}

		if (const std::optional<std::vector<std::byte>> token =
				IssueContentGrant(RELAY_SESSION, WallSeconds(), RELAY_GRANT_SECONDS)) {
			ContentLink->UseGrant(*token);
		} else if (upstreamNeedsGrant) {
			// **Said out loud, because the symptom is a manifest that arrives
			// and a bundle that never does.** An origin admits a fetch against a
			// grant and nothing else, so a relay with an HTTP source and no
			// grant to present serves its clients a catalogue of content it
			// cannot get - which reads as content corruption a long way from
			// here.
			ENGINE_WARN(
				"server: relaying from an origin needs --content-store and --content-grant-key so this "
				"server can issue itself a grant - bundles will be refused without one"
			);
		}

		ENGINE_INFO(
			"server: content mode relay - {} source(s), first is '{}'", sources.size(), sources.front().Name
		);
		return true;
	}

	void Server::OfferContentDirectory(engine::replication::ClientId client) {
		if (Replication == nullptr) {
			return;
		}

		engine::game::ContentDirectory directory;

		// **Endpoints only in `Redirect`, and the publisher key in both.** A
		// relaying server has nowhere to point a client at - it *is* where the
		// content comes from - but a client still needs a root of trust, because
		// relayed bytes are verified exactly as fetched ones are. Naming origins
		// in relay mode would hand a client a second way to get content that this
		// deployment deliberately did not give it.
		if (Settings.ContentDelivery == ContentMode::Redirect) {
			if (ContentService) {
				if (const std::optional<std::string> endpoint =
						PublicContentEndpoint(Settings.ContentPublicHost, ContentService->Local().Port)) {
					directory.Endpoints.push_back(
						engine::game::ContentEndpoint{
							.Name = "server-assets",
							.Kind = "http",
							.Location = *endpoint,
						}
					);
				}
			}
			for (const engine::delivery::Source &source : ConfiguredContentSources()) {
				if (directory.Endpoints.size() >= engine::game::MAXIMUM_CONTENT_ENDPOINTS) {
					break;
				}
				if (source.Kind != engine::delivery::SourceKind::Http) {
					continue;
				}
				directory.Endpoints.push_back(
					engine::game::ContentEndpoint{
						.Name = source.Name,
						.Kind = "http",
						.Location = source.Location,
					}
				);
			}

			if (const std::optional<std::vector<std::byte>> token =
					IssueContentGrant(client.Index + 1u, WallSeconds())) {
				// **The grant is what lets `cdn::Gate` admit this client without
				// the origin knowing anything about sessions or players.** The
				// origin decides nothing about who; this process does, and it says
				// so once.
				directory.Grant = *token;
			}
		}
		directory.PublisherKey = Settings.ContentPublisherKey;

		if (directory.Endpoints.empty() && directory.PublisherKey.empty()) {
			// Nothing to say. Saying it anyway would make a client rebuild its
			// delivery client for no reason.
			return;
		}

		const std::vector<std::byte> message = engine::game::EncodeContentDirectory(directory);
		if (!Replication->SendTo(client, message, PollNow)) {
			// **Not fatal, and said out loud.** A client that never hears where
			// content is falls back to whatever it was configured with, which on a
			// client configured with nothing is a world of missing textures.
			ENGINE_WARN("server: could not tell client {} where content is", client.Index);
		}
	}

	bool Server::Initialise(const Options &options) {
		Settings = options;
		// Stop is process-global because signal handlers cannot borrow a host. A
		// fresh host must clear a prior host's stop before any early return.
		StopRequested.store(false);
		if (Settings.ParentProcess != 0 && !engine::parallel::WatchParent(Settings.ParentProcess)) {
			ENGINE_ERROR("the process this server was told to follow has already ended");
			return false;
		}
		if (Settings.BenchmarkWaitForClient && (Settings.BenchmarkReport.empty() || !Settings.Listening)) {
			ENGINE_ERROR("--benchmark-wait-for-client requires --benchmark-report and --listen");
			return false;
		}
		if (!Settings.BenchmarkReport.empty() &&
			(!std::isfinite(Settings.BenchmarkSeconds) || Settings.BenchmarkSeconds <= 0.0 ||
			 !std::isfinite(Settings.BenchmarkWarmup) || Settings.BenchmarkWarmup < 0.0 ||
			 Settings.DataFactory)) {
			ENGINE_ERROR(
				"benchmark reports require a positive finite duration, a warm-up of zero or more and a "
				"simulation world"
			);
			return false;
		}
		if (!Settings.BenchmarkReport.empty() && !engine::core::HeapProfile::IsCompiledIn()) {
			ENGINE_ERROR("benchmark reports require allocator hooks; configure with MONO_HEAP_PROFILE=ON");
			return false;
		}
		if (Settings.DataFactory && Settings.ControlPort < 0) {
			ENGINE_ERROR("--data-factory requires --mcp-port so an external factory can create its world");
			return false;
		}
		if (Settings.DataFactory &&
			(IsHost() || Settings.HostTickExchange || Settings.Listening || !Settings.GamePath.empty() ||
			 !Settings.ReplayPath.empty() || !Settings.RecordPath.empty() || Settings.Worlds != 1 ||
			 Settings.Processes != 0 || !Settings.RemoteWorlds.empty() || !Settings.HostWorlds.empty() ||
			 Settings.Chatter || Settings.ManageWorldLifetime)) {
			ENGINE_ERROR(
				"--data-factory requires one local, unrecorded, headless world slot with no game, "
				"replication, host, chatter, or automatic lifetime management"
			);
			return false;
		}
		if (Settings.HostTickExchange && !IsHost()) return false;
		if (!CheckHostOptions() || !CheckSplitOption()) return false;
		LocalWorlds = 1;
		RemoteHosts = 0;
		AutomaticWorldPlacement = false;
		if (!ConfigureWorldPlacement()) {
			return false;
		}
		if (!Settings.DataStoreConfigured) {
			const Options defaults;
			Settings.DataStoreConfigured =
				Settings.DataStoreRoot != defaults.DataStoreRoot ||
				Settings.DataStoreProvider != defaults.DataStoreProvider ||
				Settings.DataStoreBackend != defaults.DataStoreBackend ||
				Settings.DataStoreEnvironment != defaults.DataStoreEnvironment ||
				Settings.HttpDataStore.Server != defaults.HttpDataStore.Server ||
				Settings.HttpDataStore.Host != defaults.HttpDataStore.Host ||
				Settings.HttpDataStore.TargetPrefix != defaults.HttpDataStore.TargetPrefix ||
				Settings.HttpDataStore.Authorization != defaults.HttpDataStore.Authorization ||
				Settings.HttpDataStore.MaximumPumpCalls != defaults.HttpDataStore.MaximumPumpCalls;
		}
		DataStoreReady = false;
		DataStorePersistence.reset();

		if (!Settings.AssetsDirectory.empty()) {
			engine::core::Paths::SetAssetsOverride(Settings.AssetsDirectory);
			ENGINE_INFO("assets from {}", Settings.AssetsDirectory.string());
		} else {
			(void)engine::assets::OpenBundle(engine::assets::LinkedBundle());
		}

		if (!Settings.GamePath.empty()) {
			ENGINE_INFO("hosting the scene in {}", Settings.GamePath);
		}

		if (Settings.TickRate <= 0.0) {
			ENGINE_ERROR("--tick-rate must be greater than zero");
			return false;
		}

		const unsigned processes =
			Settings.Processes > 0 ? Settings.Processes : 1u + static_cast<unsigned>(PlannedHosts());
		const unsigned configured = engine::parallel::ConfiguredWorkers();
		const auto startJobs = [configured, processes] {
			engine::parallel::Jobs::Start(
				configured != 0 ? configured : engine::parallel::WorkersPerHost(processes)
			);
		};

		// A child receives a full machine affinity mask from the unbound driver,
		// narrows it before creating workers, then sees one available processor.
		if (IsHost() && Settings.PhysicalCore != UINT32_MAX) {
			if (!engine::parallel::PinCurrentProcessToPhysicalCore(Settings.PhysicalCore)) {
				ENGINE_ERROR(
					"could not bind host '{}' to physical core {}", Settings.HostName, Settings.PhysicalCore
				);
				return false;
			}
			ENGINE_INFO("host '{}' bound to physical core {}", Settings.HostName, Settings.PhysicalCore);
		}
		if (IsHost() || !AutomaticWorldPlacement) {
			startJobs();
		}

		// Register names before any snapshot or world is built.
		RegisterServerComponents();
		engine::script::RegisterPortalTransferComponents();

		// Before the universe, whose clock and rates are the driver's to set.
		if (!Settings.JoinAddress.empty() && !JoinAsHost()) {
			return false;
		}

		engine::world::UniverseSettings universe;

		// Federated hosts do not own shared bus state.
		universe.Federated = IsHost();
		universe.WallClockEpoch = Settings.WallClock;

		engine::world::DriverSettings driver;
		driver.Universe = universe;
		driver.CoordinateHostTicks =
			!IsHost() && (!Settings.RemoteWorlds.empty() || Settings.ReservedServers > 0 || Split);
		if (Split) driver.Balance.BudgetMilliseconds = static_cast<float>(Settings.ShardBudgetMilliseconds);
		// A listening host is one replication authority and one UDP endpoint.
		// Keeping one world in it makes the process, physics state, ECS store,
		// and listener share the same failure and restart boundary.
		driver.Hosts.WorldsPerHost = Settings.Listening ? 1u : Settings.WorldsPerHost;
		driver.Hosts.SharedHosts = RemoteHosts;
		driver.Hosts.PinToPhysicalCores = AutomaticWorldPlacement && RemoteHosts > 0;
		driver.Hosts.FirstPhysicalCore = 1;
		driver.Placement.OnJoin = Settings.AcceptHostsPort >= 0;
		driver.Placement.GatherHosts = Settings.GatherHosts;
		driver.Placement.SpawnAfterSeconds = Settings.SpawnHostsAfterSeconds;
		if (Settings.SpawnHostsAfterSeconds >= 0.0) {
			// A world that may start here by then is not also held for a crowd.
			driver.Placement.GatherSeconds =
				std::min(driver.Placement.GatherSeconds, Settings.SpawnHostsAfterSeconds);
		}

		driver.Hosts.Program = Settings.HostProgram.empty() ? ThisProgram() : Settings.HostProgram;

		driver.Hosts.Arguments = {
			"--unpaced",
			"--entities",
			std::to_string(Settings.Entities),
			"--tick-rate",
			std::to_string(Settings.TickRate),

			// Carried to the child, so a world hosted in another process steps
			// and publishes at the rate this one was asked for. Without these a
			// federated universe would run the same world at two rates
			// depending on which process picked it up.
			"--physics-tick-rate",
			std::to_string(Settings.PhysicsTickRate),
			"--replication-tick-rate",
			std::to_string(Settings.ReplicationTickRate),

			"--processes",
			std::to_string(1u + PlannedHosts()),
		};
		if (Settings.CheckpointSeconds > 0.0) {
			driver.Hosts.Arguments.emplace_back("--checkpoint-seconds");
			driver.Hosts.Arguments.emplace_back(std::to_string(Settings.CheckpointSeconds));
		}
		if (!Settings.CellSpill.Root.empty()) {
			driver.Hosts.Arguments.emplace_back("--cell-spill-directory");
			driver.Hosts.Arguments.emplace_back(Settings.CellSpill.Root.string());
		}
		driver.Hosts.Arguments.emplace_back("--cell-spill-megabytes");
		driver.Hosts.Arguments.emplace_back(std::to_string(Settings.CellSpill.MaximumBytes >> 20));
		if (Settings.WallClock >= 0.0) {
			// Every process pins the same instant, or a federated world would
			// date its scripts differently from the driver's.
			driver.Hosts.Arguments.emplace_back("--wall-clock");
			driver.Hosts.Arguments.emplace_back(std::to_string(Settings.WallClock));
		}
		if (!Settings.GamePath.empty()) {
			driver.Hosts.Arguments.emplace_back("--game");
			driver.Hosts.Arguments.emplace_back(Settings.GamePath);
		}
		if (!Settings.DataStoreRoot.empty()) {
			// A child that owns a portal destination must keep the same durable
			// transfer policy as its driver. Leaving this behind makes one side
			// accept an offer that the other side is configured to refuse.
			driver.Hosts.Arguments.emplace_back("--datastore-root");
			driver.Hosts.Arguments.emplace_back(Settings.DataStoreRoot.string());
		}
		// A host logs at the level this process was asked for. A setting from the
		// environment or a file reaches it without help.
		if (const engine::core::Flag level("engine.log-level");
			level.Source() == engine::core::FlagSource::CommandLine)
			driver.Hosts.Arguments.insert(driver.Hosts.Arguments.end(), {"--log", std::string(level.Text())});
		if (Settings.Listening) {
			// A portal route ends at the host that owns the destination world. Give
			// that host its own ephemeral listener so the client can complete the
			// lease there rather than reconnecting to the source authority.
			driver.Hosts.Arguments.insert(
				driver.Hosts.Arguments.end(),
				{"--listen",
				 "--listen-port",
				 "0",
				 "--transport",
				 engine::net::Describe(Settings.Transport),
				 "--max-clients",
				 std::to_string(Settings.MaximumClients),
				 "--max-viewers",
				 std::to_string(Settings.MaximumViewers)}
			);
			for (const std::string &origin : Settings.PageOrigins)
				driver.Hosts.Arguments.insert(driver.Hosts.Arguments.end(), {"--page-origin", origin});
			if (Settings.PageWebTransport) driver.Hosts.Arguments.push_back("--page-webtransport");
			driver.Hosts.Arguments.insert(
				driver.Hosts.Arguments.end(),
				Settings.Network.Arguments.begin(),
				Settings.Network.Arguments.end()
			);
		}
		// A script reaches the same places whichever process its world is in.
		for (std::string &word : Settings.ScriptAccess.CommandLine())
			driver.Hosts.Arguments.push_back(std::move(word));
		for (std::string &word : UpscaleArguments(Settings.Upscale))
			driver.Hosts.Arguments.push_back(std::move(word));
		if (driver.CoordinateHostTicks) driver.Hosts.Arguments.emplace_back("--host-tick-exchange");
		if (Split) {
			driver.Hosts.Arguments.emplace_back("--split-world");
			driver.Hosts.Arguments.emplace_back(Settings.SplitWorld);
		}
		if (Settings.ReservedServers > 0) {
			// A host starts none itself. It needs the count to know that its
			// scripts may reserve, and the idle time to know when to end.
			driver.Hosts.Arguments.insert(
				driver.Hosts.Arguments.end(),
				{"--reserved-servers",
				 std::to_string(Settings.ReservedServers),
				 "--reserved-server-idle",
				 std::to_string(Settings.ReservedServerIdleSeconds)}
			);
		}
		if (!Settings.PresentationProgram.empty()) {
			driver.Hosts.Arguments.insert(
				driver.Hosts.Arguments.end(),
				{"--presentation-program", Settings.PresentationProgram.string()}
			);
		}
#if ENGINE_TEST_HOOKS
		if (test_support::PortalProducerRestart.Armed()) {
			const auto world = engine::core::Name::FromId(
				static_cast<uint32_t>(test_support::PortalProducerRestart.Value())
			);
			driver.Hosts.Arguments.insert(
				driver.Hosts.Arguments.end(), {"--test-portal-producer-restart", std::string(world.Text())}
			);
		}
		if (test_support::PortalAcknowledgementLoss.Armed())
			driver.Hosts.Arguments.emplace_back("--test-portal-acknowledgement-loss");
#endif
		if (!Settings.ObserveDirectory.empty()) {
			driver.Hosts.Arguments.emplace_back("--observe-dir");
			driver.Hosts.Arguments.emplace_back(Settings.ObserveDirectory.string());
			driver.Hosts.Arguments.emplace_back("--observe-trace");
			driver.Hosts.Arguments.emplace_back(std::to_string(Settings.ObserveTrace));
		}
		if (!Settings.AssetsDirectory.empty()) {
			driver.Hosts.Arguments.emplace_back("--override-assets-directory");
			driver.Hosts.Arguments.emplace_back(Settings.AssetsDirectory.string());
		}
		if (!Settings.ProfilePath.empty()) {
			driver.Hosts.Arguments.emplace_back("--profile-out");
			driver.Hosts.Arguments.emplace_back(Settings.ProfilePath.string());
		}
		if (!Settings.HeapReport.empty()) {
			driver.Hosts.Arguments.emplace_back("--heap-report");
			driver.Hosts.Arguments.emplace_back(Settings.HeapReport.string());
		}
		if (!Settings.UpdatesReport.empty()) {
			driver.Hosts.Arguments.emplace_back("--updates-report");
			driver.Hosts.Arguments.emplace_back(Settings.UpdatesReport.string());
			driver.Hosts.Arguments.emplace_back("--updates-after");
			driver.Hosts.Arguments.emplace_back(std::to_string(Settings.UpdatesAfter));
		}
		if (Settings.ProfileWindowTicks > 0) {
			driver.Hosts.Arguments.emplace_back("--profile-window");
			driver.Hosts.Arguments.emplace_back(std::to_string(Settings.ProfileWindowTicks));
		}
		if (Settings.MetricsReportSeconds > 0.0) {
			driver.Hosts.Arguments.emplace_back("--metrics-every");
			driver.Hosts.Arguments.emplace_back(std::to_string(Settings.MetricsReportSeconds));
		}

		if (Settings.Chatter) {
			driver.Hosts.Arguments.emplace_back("--chatter");
		}
		if (Settings.Listening) {
			// Every child asks the OS for its own free port. The bound value comes
			// back in its Ready frame, so no process races another over a guessed
			// range and the driver can publish the exact endpoint.
			driver.Hosts.Arguments.emplace_back("--listen");
			driver.Hosts.Arguments.emplace_back("0");
		}

		Driver_ = std::make_unique<engine::world::Driver>(driver);
		if (!IsHost() && Settings.ReservedServers > 0)
			Driver_->SetWorldProvider(
				[this](engine::core::Name wanted) -> std::optional<engine::world::WorldSettings> {
					const auto name = engine::script::SplitInstanceName(wanted.Text());
					if (name.PrivateServer.empty() ||
						std::ranges::find(ProjectPlaces, name.Place) == ProjectPlaces.end())
						return std::nullopt;
					if (Driver_->OnDemandHosts() >= Settings.ReservedServers) {
						ENGINE_WARN(
							"server: all {} reserved server(s) are in use; '{}' was not started",
							Settings.ReservedServers,
							wanted.Text()
						);
						return std::nullopt;
					}
					ENGINE_INFO("server: starting reserved server '{}'", wanted.Text());
					return HostedWorldSettings(wanted);
				}
			);
		(void)Worlds().OnState([](engine::world::WorldId,
								  engine::ecs::Store &store,
								  engine::world::WorldState state) {
			(void)engine::weather::SetWeatherWorldPaused(
				store,
				state == engine::world::WorldState::Suspended || state == engine::world::WorldState::Faulted
			);
		});
		if (Settings.DataFactory) {
			const auto prepareFactoryWorld = [this](
												 engine::ecs::Store &store, engine::ecs::Scheduler &systems
											 ) { PrepareFactoryWorld(store, systems); };
			if (!PrepareLateWorlds()) return false;
			DataFactory = std::make_unique<engine::world::DataFactorySession>(Worlds());
			DataFactory->SetRetainUnaffectedWorlds(true);
			DataFactory->SetPauseParticipant([this](
												 engine::world::WorldId world,
												 engine::world::DataFactoryPauseScope scope,
												 bool paused,
												 std::string &detail
											 ) {
				if (!Settings.DataFactory || !world.IsValid()) {
					detail = "server data-factory host does not own this world";
					return false;
				}
				if (scope == engine::world::DataFactoryPauseScope::PhysicsOnly) {
					if (Worlds().Enter(world, [paused](engine::ecs::Store &store) {
							engine::physics::SetPhysicsPaused(store, paused);
						}) != engine::world::WorldStatus::Ok) {
						detail = "server could not enter the factory world for a physics pause";
						return false;
					}
				}
				return true;
			});
			DataFactory->SetRehydrator({
				.Prepare =
					[](engine::world::Universe &universe, engine::world::WorldId world, std::string &detail) {
						if (universe.Enter(world, [](engine::ecs::Store &, engine::ecs::Scheduler &systems) {
								RegisterServerDiagnostics(systems);
							}) != engine::world::WorldStatus::Ok) {
							detail = "server could not rebuild factory scheduler state";
							return false;
						}
						return true;
					},
				.Commit =
					[this] {
						// The swapped candidate still owns the old stores during commit.
						Runtimes.clear();
						const auto worlds = Worlds().Worlds();
						PrimaryWorld = worlds.empty() ? engine::world::WorldId{} : worlds.front();
					},
				.Abort = {},
			});
			DataFactory->SetWorldLifecycle([this,
											prepareFactoryWorld,
											retiring = engine::world::WorldId{},
											survivors =
												std::vector<std::pair<engine::world::WorldId, uint64_t>>{}](
											   engine::world::DataFactoryWorldOperation operation,
											   engine::world::Universe &universe,
											   engine::world::WorldId world,
											   bool committed,
											   std::string &detail
										   ) mutable {
				if (committed) {
					const auto replaced =
						operation == engine::world::DataFactoryWorldOperation::Retire ? retiring : world;
					std::erase_if(Lives, [replaced](const WorldLife &life) {
						return life.World == replaced;
					});
					if (operation == engine::world::DataFactoryWorldOperation::Retire) {
						if (PrimaryWorld == retiring) {
							PrimaryWorld = {};
							// Teardown callbacks may remove or replace a staged survivor.
							for (const auto &[candidate, identity] : survivors) {
								if (universe.StoreIdentityOf(candidate) == identity) {
									PrimaryWorld = candidate;
									break;
								}
							}
						}
						retiring = {};
						survivors.clear();
					} else {
						// Reset's displaced store remains alive in the candidate until this callback returns.
						std::erase_if(Runtimes, [world](const auto &entry) { return entry.first == world; });
						if (!PrimaryWorld.IsValid()) PrimaryWorld = world;
					}
					return true;
				}
				if (operation == engine::world::DataFactoryWorldOperation::Retire) {
					if (!world.IsValid()) return false;
					retiring = world;
					survivors.clear();
					if (PrimaryWorld == world) {
						for (const auto candidate : universe.Worlds()) {
							if (candidate != world && !universe.IsRemote(candidate)) {
								const uint64_t identity = universe.StoreIdentityOf(candidate);
								if (identity != 0) survivors.emplace_back(candidate, identity);
							}
						}
					}
					// The scheduler retains the VM until its live store is destroyed.
					std::erase_if(Runtimes, [world](const auto &entry) { return entry.first == world; });
					return true;
				}
				bool prepared = false;
				if (!world.IsValid() ||
					universe.Enter(
						world,
						[&](engine::ecs::Store &store, engine::ecs::Scheduler &systems) {
							prepareFactoryWorld(store, systems);
							prepared = true;
						}
					) != engine::world::WorldStatus::Ok ||
					!prepared) {
					detail = "server could not prepare the isolated factory world";
					return false;
				}
				return true;
			});
			Running = true;
			ENGINE_INFO("server data-factory host ready at {:.1f} Hz", Settings.TickRate);
			return true;
		}
		if (Settings.Listening) {
			const auto nonce = network::SessionKey::Draw();
			if (!nonce) return false;
			const auto bytes = nonce->Tag({});
			engine::core::ByteReader reader(bytes);
			const uint64_t session = reader.ReadUInt64();
			if (session == 0 || !Worlds().ConfigurePresentation(session)) return false;
		}

		if (IsHost()) {
			return InitialiseHost();
		}

		if (!Settings.ReplayPath.empty()) {
			// The snapshot names script and scene components before the restore
			// callback has a world to enter. Register their class trees first.
			engine::scene::RegisterSceneClasses();
			engine::gui::RegisterGuiClasses();
			engine::effects::RegisterEffectClasses();
			engine::inputactions::RegisterInputActionClasses();
			engine::vegetation::RegisterVegetationClasses();
			(void)engine::script::ScriptClass();
			std::vector<std::byte> bytes;
			if (!ReadFile(Settings.ReplayPath, bytes)) {
				ENGINE_ERROR("could not read the recording at '{}'", Settings.ReplayPath.string());
				return false;
			}

			Replayer_ = std::make_unique<engine::world::Replayer>();
			engine::core::ByteReader reader(bytes);
			if (!Replayer_->Load(reader)) {
				ENGINE_ERROR("'{}' is not a recording this build reads", Settings.ReplayPath.string());
				return false;
			}

			// Restore state, then install the systems for this executable.
			const bool restored = Replayer_->Restore(
				Worlds(), [this](engine::world::Universe &into, engine::world::WorldId id) {
					const double physicsTickRate = into.SettingsOf(id).PhysicsTickRate;
					into.Enter(id, [&](engine::ecs::Store &store, engine::ecs::Scheduler &systems) {
						engine::scene::RegisterSceneClasses();
						RegisterServerDiagnostics(systems);
						PrepareSimulation(store, systems, physicsTickRate, Settings.CellSpill);
						InstallCollisionShapes(store);
					});
				}
			);

			if (!restored) {
				ENGINE_ERROR("the recording's snapshot could not be restored");
				return false;
			}

			PrimaryWorld = Worlds().Find(engine::core::Name(PRIMARY));

			if (Replayer_->OfHost()) {
				// Its scripts start when the first command opens its shards.
				if (!Settings.RecordPath.empty()) {
					ENGINE_ERROR("the replay of a host cannot be recorded again");
					return false;
				}
				HostExchange = std::make_unique<engine::world::TickExchangeHost>(Worlds());
				HostExchange->SetShardOpener(ShardOpening());
				HostExchange->SetShardTransfers(engine::scene::ShardTransfers());
				if (!PrimaryWorld.IsValid() && !Worlds().Worlds().empty())
					PrimaryWorld = Worlds().Worlds().front();
			} else if (!BeginRecording() || !StartScripts()) {
				// The same order as a live start: snapshot, then scripts.
				return false;
			}

			Running = true;

			ENGINE_INFO(
				"replaying {} barrier(s) from {}", Replayer_->Barriers(), Settings.ReplayPath.string()
			);
			if (!Settings.ScriptAccess.IsEmpty())
				ENGINE_WARN(
					"a replay makes no requests and opens no WebSockets, so the ones allowed to scripts are "
					"ignored"
				);
			return true;
		}

		const engine::game::ProjectKind projectKind = engine::game::ClassifyProject(Settings.GamePath);
		if (projectKind == engine::game::ProjectKind::WorldFile ||
			projectKind == engine::game::ProjectKind::GameFile ||
			projectKind == engine::game::ProjectKind::UniverseFolder ||
			projectKind == engine::game::ProjectKind::ProjectZip) {
			if (!HostProject()) {
				return false;
			}
		} else {
			// A script builds any world it is given, so its places are the ones
			// this run names.
			ProjectPlaces = Settings.RemoteWorlds;
			for (uint32_t index = 0; index < LocalWorlds; index++) {
				ProjectPlaces.push_back(WorldName(index));
				engine::world::WorldSettings world;
				world.Name = engine::core::Name(WorldName(index));
				world.TickRate = Settings.TickRate;
				world.PhysicsTickRate = Settings.PhysicsTickRate;
				world.ReplicationTickRate = Settings.ReplicationTickRate;

				const engine::world::WorldId id = Worlds().Create(world);
				if (!id.IsValid()) {
					ENGINE_ERROR("could not create local world '{}'", world.Name.Text());
					return false;
				}
				if (!PrimaryWorld.IsValid()) {
					PrimaryWorld = id;
				}

				bool built = false;
				const auto status = Worlds().Enter(
					id, [this, &built](engine::ecs::Store &store, engine::ecs::Scheduler &systems) {
						built = BuildWorld(store, systems);
					}
				);
				if (status != engine::world::WorldStatus::Ok || !built) return false;
			}
		}

		if (!LoadDataStore()) {
			return false;
		}

		// **The snapshot comes before the scripts.** A replay runs their
		// top-level code again, so a snapshot of the world they built would
		// replay with every part built twice.
		if (!BeginRecording() || !StartScripts()) {
			return false;
		}

		if (!StartHosts()) {
			return false;
		}
		if (!PrimaryWorld.IsValid()) {
			PrimaryWorld = Worlds().Find(engine::core::Name(PRIMARY));
		}
		if (!PrimaryWorld.IsValid()) {
			ENGINE_ERROR("the primary world was not registered locally or by a host");
			return false;
		}

		if (AutomaticWorldPlacement) {
			// Hosts inherited the full mask and have already narrowed themselves.
			// The driver narrows last so later children are not born on core zero.
			if (!engine::parallel::PinCurrentProcessToPhysicalCore(0)) {
				ENGINE_ERROR("could not bind the world driver to physical core 0");
				return false;
			}
			startJobs();
			ENGINE_INFO(
				"distributed {} world(s) across {} process(es): {} local, {} remote host(s); main reserved "
				"for presentation",
				Settings.Worlds,
				Settings.Processes,
				LocalWorlds,
				RemoteHosts
			);
		}

		if (!BeginListening()) {
			return false;
		}

		// After the listening socket, because the port it announces is the one
		// that was bound rather than the one that was asked for.
		if (!BeginAnnouncing()) {
			return false;
		}

		PrintStartupBanner();

		if (!BeginServingContent()) {
			return false;
		}

		// After the origin, because a relay presents the grant this process
		// issues and there is nothing to issue one against until it exists.
		if (!BeginRelayingContent()) {
			return false;
		}

		Running = true;
		ENGINE_INFO("server ready at {:.1f} Hz", Settings.TickRate);
		return true;
	}

	bool Server::LoadDataStore() {
		PersistedDataStore.clear();
		DataStorePersistence.reset();
		if (Settings.DataStoreProvider == engine::datastore::Provider::File &&
			Settings.DataStoreRoot.empty()) {
			DataStoreReady = true;
			return true;
		}

		const bool remote = Settings.DataStoreProvider == engine::datastore::Provider::Http;
		const bool sqlite = !remote && Settings.DataStoreBackend == engine::datastore::Backend::SQLite;
		const engine::core::Name adapterName(
			remote ? engine::datastore::HTTP_DATASTORE_ADAPTER
				   : (sqlite ? engine::datastore::SQLITE_DATASTORE_ADAPTER
							 : engine::world::FILE_DATASTORE_ADAPTER)
		);
		const engine::core::Name storeName(engine::world::DEFAULT_DATASTORE);
		auto persistence = std::make_unique<engine::world::DataStoreRouter>();
		std::unique_ptr<engine::world::DataStoreAdapter> adapter;
		if (remote) {
			adapter = engine::datastore::MakeHttpDataStoreAdapter(Settings.HttpDataStore);
		} else if (sqlite) {
			adapter = engine::datastore::MakeSqliteDataStoreAdapter(
				Settings.DataStoreRoot, Settings.DataStoreEnvironment
			);
		} else {
			adapter = engine::world::MakeFileDataStoreAdapter(
				Settings.DataStoreRoot, Settings.DataStoreEnvironment
			);
		}
		if (!persistence->AddAdapter(adapterName, std::move(adapter)) ||
			!persistence->Assign(storeName, adapterName)) {
			ENGINE_ERROR("could not configure the DataStore persistence route");
			return false;
		}

		const std::string location =
			remote ? "http://" + Settings.HttpDataStore.Server.Text() + Settings.HttpDataStore.TargetPrefix
				   : (sqlite ? engine::datastore::SqliteDataStorePath(
								   Settings.DataStoreRoot, Settings.DataStoreEnvironment
							   )
								   .string()
							 : engine::world::DataStoreFilePath(
								   Settings.DataStoreRoot, Settings.DataStoreEnvironment, storeName
							   )
								   .string());
		std::string error;
		const engine::world::DataStoreStatus loaded = persistence->Load(storeName, PersistedDataStore, error);
		if (loaded == engine::world::DataStoreStatus::NotFound) {
			ENGINE_INFO(
				"DataStore {} environment is empty at '{}'",
				engine::world::Describe(Settings.DataStoreEnvironment),
				location
			);
			DataStorePersistence = std::move(persistence);
			DataStoreReady = true;
			return true;
		}
		if (loaded != engine::world::DataStoreStatus::Ok) {
			ENGINE_ERROR(
				"could not load DataStore '{}': {}",
				location,
				error.empty() ? engine::world::Describe(loaded) : error
			);
			PersistedDataStore.clear();
			return false;
		}
		if (Worlds().ReplaceSharedStoreEntries(engine::world::BusKind::DataStore, PersistedDataStore) !=
			engine::world::BusStatus::Ok) {
			ENGINE_ERROR("could not install DataStore '{}'", location);
			PersistedDataStore.clear();
			return false;
		}
		ENGINE_INFO("loaded {} DataStore record(s) from '{}'", PersistedDataStore.size(), location);
		DataStorePersistence = std::move(persistence);
		DataStoreReady = true;
		return true;
	}

	bool Server::FlushPortalTransferDecisions() {
		if (Settings.DataStoreRoot.empty() || !PrimaryWorld.IsValid()) return false;
		std::vector<engine::script::PortalTransferDecision> pending;
		Worlds().Enter(PrimaryWorld, [&](engine::ecs::Store &store) {
			pending = engine::script::PortalTransferPendingDecisions(store);
		});
		std::vector<PortalJournalRecord> writes;
		for (const auto &decision : pending)
			if (!PortalJournalPending(DurablePortalTransferDecisions, decision))
				writes.push_back({decision, PortalJournalOutcome::Commit});
		if (!AppendPortalJournal(PortalJournalPath(Settings, Worlds().NameOf(PrimaryWorld)), writes))
			return false;
		for (const auto &write : writes) {
			auto existing = std::find_if(
				DurablePortalTransferDecisions.begin(),
				DurablePortalTransferDecisions.end(),
				[&](const auto &prior) {
					return prior.Decision.Receipt.Id == write.Decision.Receipt.Id &&
						   prior.Decision.Receipt.Fence == write.Decision.Receipt.Fence &&
						   prior.Decision.Body.Key == write.Decision.Body.Key &&
						   prior.Decision.Body.Generation == write.Decision.Body.Generation;
				}
			);
			if (existing == DurablePortalTransferDecisions.end())
				DurablePortalTransferDecisions.push_back(write);
			else
				*existing = write;
		}
		Worlds().Enter(PrimaryWorld, [&](engine::ecs::Store &store) {
			for (const auto &decision : pending)
				(void)engine::script::MarkPortalTransferDurable(
					store, decision.Receipt.Id, decision.Receipt.Fence.BaselineHash
				);
		});
		// A decision whose destination acknowledged the commit is final: record
		// that, so a restart does not replay it and compaction can drop it.
		std::vector<engine::script::PortalTransferReceipt> receipts;
		Worlds().Enter(PrimaryWorld, [&](engine::ecs::Store &store) {
			receipts = engine::script::PortalTransferReceipts(store);
		});
		std::vector<PortalJournalRecord> completed;
		for (const auto &record : DurablePortalTransferDecisions) {
			if (record.Outcome != PortalJournalOutcome::Commit) continue;
			const bool done = std::any_of(receipts.begin(), receipts.end(), [&](const auto &receipt) {
				return receipt.Id == record.Decision.Receipt.Id &&
					   receipt.Fence == record.Decision.Receipt.Fence &&
					   receipt.Stage == engine::script::PortalTransferStage::Committed;
			});
			if (done) completed.push_back({record.Decision, PortalJournalOutcome::Completed});
		}
		if (completed.empty()) return true;
		const auto path = PortalJournalPath(Settings, Worlds().NameOf(PrimaryWorld));
		if (!AppendPortalJournal(path, completed)) return false;
		for (auto &record : DurablePortalTransferDecisions)
			for (const auto &done : completed)
				if (PortalJournalContains(std::span{&done, size_t{1}}, record.Decision))
					record.Outcome = PortalJournalOutcome::Completed;
		// Keep the file well under the load cap.
		constexpr size_t COMPACT_AFTER = 256;
		const auto finished = std::count_if(
			DurablePortalTransferDecisions.begin(),
			DurablePortalTransferDecisions.end(),
			[](const auto &record) { return record.Outcome == PortalJournalOutcome::Completed; }
		);
		if (static_cast<size_t>(finished) >= COMPACT_AFTER)
			return CompactPortalJournal(path, DurablePortalTransferDecisions);
		return true;
	}

	bool Server::FlushDataStore() {
		if (!DataStoreReady || DataStorePersistence == nullptr) {
			return true;
		}
		const auto records = Worlds().SharedStoreEntries(engine::world::BusKind::DataStore);
		if (records == PersistedDataStore) {
			return true;
		}

		const engine::core::Name storeName(engine::world::DEFAULT_DATASTORE);
		std::string location;
		if (Settings.DataStoreProvider == engine::datastore::Provider::Http) {
			location = "http://" + Settings.HttpDataStore.Server.Text() + Settings.HttpDataStore.TargetPrefix;
		} else if (Settings.DataStoreBackend == engine::datastore::Backend::SQLite) {
			location =
				engine::datastore::SqliteDataStorePath(Settings.DataStoreRoot, Settings.DataStoreEnvironment)
					.string();
		} else {
			location = engine::world::DataStoreFilePath(
						   Settings.DataStoreRoot, Settings.DataStoreEnvironment, storeName
			)
						   .string();
		}
		std::string error;
		const engine::world::DataStoreStatus status = DataStorePersistence->Save(storeName, records, error);
		if (status != engine::world::DataStoreStatus::Ok) {
			ENGINE_ERROR(
				"could not persist DataStore '{}': {}",
				location,
				error.empty() ? engine::world::Describe(status) : error
			);
			return false;
		}
		PersistedDataStore = records;
		return true;
	}

	bool Server::HostProject() {
		engine::game::GameInfo info;
		std::string error;
		auto opened = LoadProjectWorlds(Worlds(), Settings.GamePath, info);
		if (!opened) {
			return false;
		}
		if (Settings.AcceptHostsPort >= 0 || (Settings.AwaitGrants && GrantDocuments.empty())) {
			auto documents = WorldDocuments(Worlds());
			if (!documents) {
				return false;
			}
			if (Settings.AcceptHostsPort >= 0) ContentIdentity = IdentityOf(*documents, Settings.SplitWorld);
			if (Settings.AwaitGrants) GrantDocuments = std::move(*documents);
		}
		ProjectPlaces.clear();
		for (const auto id : Worlds().Worlds())
			ProjectPlaces.emplace_back(Worlds().NameOf(id).Text());
		if (!MakeShardWorlds()) return false;
		if (IsHost()) {
			for (const auto &name : Settings.HostWorlds) {
				// A reserved server is a copy of the place under a name of its own.
				// The place itself stays reachable as a remote world.
				if (const auto parts = engine::script::SplitInstanceName(name);
					!parts.PrivateServer.empty()) {
					const auto place = Worlds().Find(engine::core::Name(parts.Place));
					const std::string copy =
						place.IsValid() ? engine::game::WriteWorldDocument(Worlds(), place, error) : "";
					if (copy.empty() ||
						!engine::game::ReadWorldDocument(Worlds(), copy, engine::core::Name(name), error)
							 .IsValid()) {
						ENGINE_ERROR("reserved server '{}' could not be built: {}", name, error);
						return false;
					}
				}
				if (!Worlds().Find(engine::core::Name(name)).IsValid()) {
					ENGINE_ERROR("granted world '{}' is absent from the project", name);
					return false;
				}
			}
			for (const auto id : Worlds().Worlds()) {
				const auto settings = Worlds().SettingsOf(id);
				if (std::find(Settings.HostWorlds.begin(), Settings.HostWorlds.end(), settings.Name.Text()) !=
					Settings.HostWorlds.end())
					continue;
				if (Worlds().Destroy(id) != engine::world::WorldStatus::Ok ||
					!Worlds().CreateRemote(settings, engine::core::Name("presentation-driver")).IsValid())
					return false;
			}
		} else {
			// Leave child-owned worlds for the driver to register before any scripts run.
			for (const auto &name : Settings.RemoteWorlds) {
				const auto id = Worlds().Find(engine::core::Name(name));
				if (id.IsValid() && Worlds().Destroy(id) != engine::world::WorldStatus::Ok) return false;
			}
		}
		if (!Settings.DataStoreConfigured && info.DataStore.Enabled) {
			const auto backend = engine::datastore::BackendOf(info.DataStore.Backend);
			if (!backend) {
				ENGINE_ERROR(
					"--game '{}' declares unsupported DataStore backend '{}'",
					Settings.GamePath,
					info.DataStore.Backend
				);
				return false;
			}
			// A ZIP's manifest lives in a private extraction removed at shutdown.
			// Put durable state beside the deployment instead, under one package-
			// specific directory so neighbouring games never share a live store.
			if (opened->Temporary()) {
				std::error_code absoluteError;
				const std::filesystem::path package =
					std::filesystem::absolute(Settings.GamePath, absoluteError);
				if (absoluteError) {
					ENGINE_ERROR("--game '{}' has no durable DataStore location", Settings.GamePath);
					return false;
				}
				Settings.DataStoreRoot =
					package.parent_path() / (package.filename().string() + ".data") / info.DataStore.Root;
			} else {
				Settings.DataStoreRoot = opened->Entrypoint().parent_path() / info.DataStore.Root;
			}
			Settings.DataStoreProvider = engine::datastore::Provider::File;
			Settings.DataStoreBackend = *backend;
			Settings.DataStoreEnvironment = engine::world::SharedStoreEnvironment::Live;
		}

		ProjectContentStore.clear();
		ProjectContentSources.clear();
		ProjectPublisherKey =
			opened->Package().FormatVersion == 0 ? info.PublisherKey : opened->Package().PublisherKey;
		const std::string effectivePublisherKey =
			Settings.ContentPublisherKey.empty() ? ProjectPublisherKey : Settings.ContentPublisherKey;
		const std::filesystem::path candidateStore =
			opened->Assets().empty() ? info.Assets : opened->Assets();
		if (!candidateStore.empty()) {
			const auto store = engine::assets::ChunkStore::Open(candidateStore, false);
			if (store) {
				engine::assets::SignatureBytes signature;
				const auto manifest = store->ReadManifest(signature);
				const auto publisher = engine::assets::PublicKey::FromHex(effectivePublisherKey);
				if (manifest && publisher &&
					engine::assets::VerifyManifestRoot(manifest->Root(), signature, *publisher)) {
					ProjectContentStore = candidateStore;
				} else if (manifest) {
					ENGINE_ERROR("--game '{}' has an untrusted local asset catalogue", Settings.GamePath);
					return false;
				}
			}
		}

		const std::vector<engine::game::UniverseCdn> publicCdns =
			opened->Package().FormatVersion == 0 ? info.Cdns : opened->Package().Cdns;
		if (Settings.AllowPackageHttp) {
			for (const engine::game::UniverseCdn &cdn : publicCdns) {
				ProjectContentSources.push_back(
					engine::delivery::Source{
						.Name = cdn.Name,
						.Kind = engine::delivery::SourceKind::Http,
						.Location = cdn.Location,
						.Enabled = true,
						.Role = engine::delivery::SourceRole::Read,
					}
				);
			}
		}
		if (ProjectContentStore.empty() && Settings.ContentSources.empty() && Settings.ContentStore.empty() &&
			!publicCdns.empty() && !Settings.AllowPackageHttp) {
			ENGINE_ERROR(
				"--game '{}' has no local catalogue and package HTTP sources are denied", Settings.GamePath
			);
			return false;
		}
		if (Settings.ContentPublisherKey.empty()) {
			Settings.ContentPublisherKey = ProjectPublisherKey;
		}
		if (Settings.ContentStore.empty() && !ProjectContentStore.empty()) {
			Settings.ContentStore = ProjectContentStore;
		}
		if (!Settings.ContentDeliveryConfigured && opened->Package().FormatVersion != 0) {
			Settings.ContentDelivery =
				opened->Package().Delivery == engine::game::ProjectDeliveryPreference::Redirect
					? ContentMode::Redirect
					: ContentMode::Relay;
		}

		if (!ProjectPublisherKey.empty() || !ProjectContentStore.empty() || !ProjectContentSources.empty()) {
			const std::vector<engine::delivery::Source> effectiveSources = ConfiguredContentSources();
			engine::delivery::ValidationOptions validation;
			validation.HttpDeclared = true;
			// Package HTTP sources have already been filtered above. Any HTTP source
			// left here was explicitly supplied by the operator and remains authoritative.
			validation.HttpAllowed = true;
			validation.CataloguePresent = !effectiveSources.empty();
			validation.CatalogueTrusted =
				engine::assets::PublicKey::FromHex(Settings.ContentPublisherKey).has_value();
			validation.RequireComplete = opened->Package().FormatVersion != 0;
			validation.CatalogueComplete =
				opened->Package().FormatVersion != 0 || !ProjectContentStore.empty();
			validation.ValidateDeployment = true;
			validation.RelayRequested = Settings.ContentDelivery == ContentMode::Relay;
			validation.RelayAvailable = !effectiveSources.empty();
			validation.RedirectAvailable =
				!Settings.ContentStore.empty() &&
				PublicContentEndpoint(
					Settings.ContentPublicHost, Settings.ContentPort == 0 ? 1 : Settings.ContentPort
				)
					.has_value() &&
				Settings.ContentGrantKey.size() == engine::assets::GrantKey::BYTES * 2;
			const engine::delivery::ValidationReport deliveryReport =
				engine::delivery::ValidateSources(effectiveSources, validation);
			if (!deliveryReport.Passed()) {
				const auto failed = std::find_if(
					deliveryReport.Findings.begin(),
					deliveryReport.Findings.end(),
					[](const engine::delivery::ValidationFinding &finding) {
						return finding.Severity == engine::delivery::ValidationSeverity::Error;
					}
				);
				ENGINE_ERROR(
					"--game '{}' content validation failed: {}",
					Settings.GamePath,
					failed == deliveryReport.Findings.end() ? "unknown validation error" : failed->Explanation
				);
				return false;
			}
		}
		HostedProject = std::make_unique<engine::game::OpenedProject>(std::move(*opened));

		const auto worlds = Worlds().Worlds();
		if (worlds.empty()) {
			ENGINE_ERROR("--game '{}' holds no worlds", Settings.GamePath);
			return false;
		}

		// A supervised host runs only its granted worlds and streams its first grant.
		// An unsupervised project runs every local world and streams the first one.
		// A host that waits for grants has none until the first one.
		if (!IsHost()) {
			PrimaryWorld = worlds.front();
		} else if (!Settings.HostWorlds.empty()) {
			PrimaryWorld = Worlds().Find(engine::core::Name(Settings.HostWorlds.front()));
		}

		for (const engine::world::WorldId id : worlds) {
			if (Worlds().IsRemote(id)) {
				continue;
			}
			if (!OpenCells(id)) return false;
			PrepareProjectWorld(id);
		}
		if (!DistributeShards()) return false;

		ENGINE_INFO(
			"hosting '{}' - {} world(s), serving '{}'",
			info.Name.IsValid() ? info.Name.Text() : "game",
			worlds.size(),
			PrimaryWorld.IsValid() ? Worlds().NameOf(PrimaryWorld).Text() : "none yet"
		);
		return true;
	}

	void Server::PrepareProjectWorld(engine::world::WorldId world) {
		// Read before the borrow, so the settings lookup is not made from
		// inside the world it is asking about.
		const double physicsTickRate = Worlds().SettingsOf(world).PhysicsTickRate;
		const bool chatter = Settings.Chatter && (world == PrimaryWorld || !PrimaryWorld.IsValid());

		Worlds().Enter(
			world,
			[this, chatter, physicsTickRate](engine::ecs::Store &store, engine::ecs::Scheduler &systems) {
				// A standalone world may intentionally omit the standard
				// service roots. Furnish them before scripts ask for
				// Workspace or any server-side service. Both calls are
				// idempotent for saved projects that already carry them.
				(void)engine::scene::InstallServices(store);
				(void)engine::gui::InstallGuiServices(store);
				(void)engine::script::InstallDefaultPlayerScripts(store);
				SetUpscaling(store);

				// **Before the scripts, because a script may create a
				// part.** `PreparePhysicsWorld` calls `Store::Observe`,
				// which moves every row already carrying the component
				// into an archetype with somewhere to put the change
				// bits - a structural change, and one that is free on an
				// empty world and a re-shuffle on a populated one.
				PrepareSimulation(store, systems, physicsTickRate, Settings.CellSpill);

				// **Beside the physics, because it is what the physics
				// resolves a mesh collider through.** See `ContentShapes`.
				InstallCollisionShapes(store);

				if (chatter) {
					store.SetResource(Chatter{engine::core::Name(CHATTER_TOPIC)});
				}
			}
		);
	}

	bool Server::StartScripts() {
		for (const engine::world::WorldId id : Worlds().Worlds()) {
			// A shard's start when it is opened, in the first tick it is given.
			if (!Worlds().IsRemote(id) && !IsShard(Worlds().NameOf(id)) && !StartScriptsOf(id)) {
				return false;
			}
		}
		return true;
	}

	bool Server::StartScriptsOf(engine::world::WorldId id) {
		// A scene is one script, so its failure leaves nothing to serve. In a
		// project one broken script leaves the healthy ones running.
		const bool scene = HostedProject == nullptr && Replayer_ == nullptr;
		engine::script::RuntimeLimits limits;
		limits.Role = engine::script::HostRole::OfServer();
		// What came from outside is not in a recording, so a replay's scripts are
		// told the host allows nothing.
		if (Replayer_ == nullptr) Settings.ScriptAccess.Allow(limits);

		const double scriptTickRate = Worlds().SettingsOf(id).ScriptTickRate;
		std::string failure;
		bool started = false;
		Worlds().Enter(id, [&](engine::ecs::Store &store, engine::ecs::Scheduler &systems) {
			// The same call the studio's Play makes. A replayed snapshot keeps
			// its script cadence; a fresh world has none and gets its rate.
			auto runtime = engine::game::StartWorldScripts(
				store,
				systems,
				limits,
				failure,
				nullptr,
				scriptTickRate,
				engine::game::ScriptClockStart::Preserve
			);
			if (!runtime) return;
			started = true;
			Runtimes.emplace_back(id, std::move(runtime));
		});

		if (!failure.empty()) {
			ENGINE_ERROR("world '{}': {}", Worlds().NameOf(id).Text(), failure);
		}
		// A rejected world language has no runtime and refuses hosting.
		return started && (!scene || failure.empty());
	}

	bool Server::BuildWorld(engine::ecs::Store &store, engine::ecs::Scheduler &scheduler) {
		RegisterServerDiagnostics(scheduler);
		// Both the default Luau field and an explicit game use the server's
		// physics and character systems. Prepare them before either script runs.
		PrepareSimulation(store, scheduler, Settings.PhysicsTickRate, Settings.CellSpill);
		InstallCollisionShapes(store);
		std::string error;
		if (Settings.GamePath.empty()) {
			// The default benchmark field is authored and moved by Luau. The host
			// only passes the requested count through a serialized world attribute.
			engine::scene::RegisterSceneClasses();
			const engine::ecs::Entity workspace = engine::scene::InstallServices(store);
			(void)engine::script::InstallDefaultPlayerScripts(store);
			engine::ecs::AttributeValue count;
			count.Type = engine::ecs::PropertyType::Double;
			count.Double = Settings.Entities;
			if (!engine::ecs::SetAttribute(
					store, workspace, engine::core::Name("ServerDefaultCount"), count
				)) {
				ENGINE_ERROR("the default scene could not receive its entity count");
				return false;
			}
			const std::string path = engine::examples::ExamplePath("ServerDefault.luau");
			if (!engine::examples::MountScene(store, path, error)) {
				ENGINE_ERROR("default scene '{}' failed:\n{}", path, error);
				return false;
			}
		} else {
			// The same mount the client makes, over the same file. A server that
			// authored the scene differently would disagree with its own replicas.
			if (!engine::examples::MountScene(store, Settings.GamePath, error)) {
				ENGINE_ERROR("--game '{}' failed:\n{}", Settings.GamePath, error);
				return false;
			}
		}
		SetUpscaling(store);
		if (Settings.Chatter) {
			store.SetResource(Chatter{engine::core::Name(CHATTER_TOPIC)});
		}
		return true;
	}

	void Server::SetUpscaling(engine::ecs::Store &store) const {
		if (!Settings.ReplayPath.empty()) return;
		static const engine::core::Name LIGHTING("Lighting");
		const engine::ecs::Entity lighting =
			engine::scene::ServiceOf(store, engine::ecs::Classes::Find(LIGHTING));
		if (lighting == engine::ecs::NULL_ENTITY) return;
		const auto *held = store.Get<engine::scene::UpscaleOptions>(lighting);
		const engine::scene::UpscaleOptions before =
			held == nullptr ? engine::scene::UpscaleOptions{} : *held;
		engine::scene::UpscaleOptions next = before;
		(void)engine::scene::ApplyUpscaleWords(next, Settings.Upscale);
		if (next != before) store.Set(lighting, next);
	}

	void Server::TellPages() {
		const int64_t now = int64_t(WallSeconds());
		if (PageCertificateAt == nullptr || !Identity || now < PagesToldUntil) return;
		// This week's certificate and the next one's, so what is logged works for a week at least.
		const auto shown = PageCertificateAt(now);
		const auto next = PageCertificateAt(now + engine::net::quic::PageCertificate::PERIOD_SECONDS);
		if (shown == nullptr || next == nullptr) return;
		PagesToldUntil = shown->ShownUntil();
		ENGINE_INFO(
			"a web page joins over WebTransport with ?server=ADDRESS:{}&key={}&cert={}&cert={}",
			ListeningOn().Port,
			Identity->Public().ToHex(),
			engine::assets::ContentHash{std::bit_cast<std::array<uint8_t, 32>>(shown->Hash())}.ToHex(),
			engine::assets::ContentHash{std::bit_cast<std::array<uint8_t, 32>>(next->Hash())}.ToHex()
		);
	}

	bool Server::BeginListening() {
		if (!Settings.Listening) {
			return true;
		}

		// **The identity is read before the socket is bound rather than after it.** Under QUIC the
		// seed is the TLS one, so it is part of how the listener is built, and the certificate that web
		// pages are shown follows from it.
		std::array<std::byte, engine::assets::SigningKey::SEED_BYTES> seed{};
		if (!Settings.IdentityKey.empty()) {
			if (!ParseHex(Settings.IdentityKey, seed)) {
				ENGINE_ERROR("server: --identity-key is not {} hex characters", seed.size() * 2);
				return false;
			}
		} else {
			const auto ephemeral = network::SessionKey::Draw();
			if (!ephemeral) return false;
			seed = ephemeral->Tag({});
		}

		engine::net::TransportSettings socket;
		PageCertificateAt = nullptr;
		if (Settings.PageWebTransport && Settings.PageOrigins.empty())
			ENGINE_WARN("--page-webtransport does nothing without a --page-origin to let in");
		const bool tunnels = Settings.PageWebTransport && !Settings.PageOrigins.empty();
		if (tunnels) socket.MaximumDatagram = engine::net::Transport::MAXIMUM_WRAPPED_BYTES;
		std::unique_ptr<engine::net::Transport> bound =
			engine::net::MakeUdpTransport(Settings.ListenPort, socket);
		if (bound == nullptr) {
			ENGINE_ERROR("could not bind UDP port {}", Settings.ListenPort);
			return false;
		}
		if (!Settings.PageOrigins.empty()) {
			engine::net::PageSettings pages;
			pages.Origins = Settings.PageOrigins;
			// A page that reconnects holds two for a while.
			pages.MaximumPages = 2 * (size_t(Settings.MaximumClients) + Settings.MaximumViewers);
			if (tunnels) {
				pages.Datagrams = engine::net::WebTransportSettings{
					seed, [] { return engine::core::Clock::Seconds(); }, [] { return int64_t(WallSeconds()); }
				};
				PagesToldUntil = 0;
				PageCertificateAt = [seed](int64_t at) {
					return engine::net::quic::PageCertificate::Make(seed, at);
				};
			}
			std::string refused;
			bound = engine::net::MakePageTransport(std::move(bound), pages, &refused);
			// A port the system chose for UDP can be taken for TCP, so another one is asked for.
			for (int attempt = 0; bound == nullptr && Settings.ListenPort == 0 && attempt < 8; attempt++)
				bound =
					engine::net::MakePageTransport(engine::net::MakeUdpTransport(0, socket), pages, &refused);
			if (bound == nullptr) {
				ENGINE_ERROR("no web page can join: {}", refused);
				return false;
			}
			ENGINE_INFO("web pages may join on TCP port {}", bound->Local().Port);
		}
		Socket = engine::net::Condition(std::move(bound), Settings.Network, engine::net::LinkEnd::Server);

		// **The anti-entropy audit is on for a real server and off by default in
		// the library**, and the split is deliberate rather than timid. What it
		// finds is a client quietly disagreeing with the world on a value
		// nothing is moving - which no delta reports and which, on a game
		// server, nobody is standing over the logs to notice. The cost is a
		// small message every eight ticks per client. See `Audit.hpp` for why
		// the default cannot simply be on: it is the one thing that speaks on a
		// world at rest, and a caller measuring an idle link has to have said
		// yes to that.
		engine::replication::ListenerSettings streaming;
		streaming.Authority.Audit.Enabled = true;
		streaming.MaximumClients = size_t(Settings.MaximumClients) + Settings.MaximumViewers;

		streaming.Wire = Settings.Transport;
		if (engine::net::Serves(Settings.Transport, engine::net::WireKind::Quic)) {
			// **No unauthenticated QUIC mode, and an operator that gave no key
			// still gets a server.** A QUIC handshake needs an identity whether
			// or not anybody pinned it, so the listener draws an ephemeral one
			// when none is supplied and says so - the alternative is a default
			// transport that refuses to start without a flag.
			streaming.Quic.Connection.Tls.Seed = seed;
			streaming.Quic.Connection.Tls.HasSeed = true;
			// The ceiling is the one a game already stated, and it survives above
			// the congestion controller rather than instead of it.
			streaming.Quic.BytesPerTick = streaming.Session.Link.BytesPerTick;
		}

		Replication = std::make_unique<engine::replication::Listener>(*Socket, streaming);
		if (Settings.ControlPort >= 0) {
			if (!ReplicationObservationRecords)
				ReplicationObservationRecords =
					std::make_unique<engine::replication::ReplicationObservations>();
			else
				ReplicationObservationRecords->Clear();
		}

		AdmittedClientKeys.clear();
		for (const std::string &text : Settings.AdmittedKeys) {
			const std::optional<engine::assets::PublicKey> key = engine::assets::PublicKey::FromHex(text);
			if (!key.has_value()) {
				ENGINE_ERROR("server: an --admit-key value is not 64 lowercase hex characters");
				return false;
			}
			if (std::find(AdmittedClientKeys.begin(), AdmittedClientKeys.end(), *key) ==
				AdmittedClientKeys.end()) {
				AdmittedClientKeys.push_back(*key);
			}
		}
		AdmissionRestricted = !Settings.AdmittedKeys.empty();
		Replication->SetClientPolicy(
			[this](engine::replication::ClientId, const engine::assets::PublicKey &key) {
				return !AdmissionRestricted || (ImageIdentity && key == *ImageIdentity) ||
					   std::find(AdmittedClientKeys.begin(), AdmittedClientKeys.end(), key) !=
						   AdmittedClientKeys.end();
			}
		);
		Replication->RequireClientIdentity(AdmissionRestricted);
		if (AdmissionRestricted) {
			ENGINE_INFO("replication admission restricted to {} client key(s)", AdmittedClientKeys.size());
		}

		if (!Replication->Admitting()) {
			// The admission challenge is drawn from operating system entropy and
			// there was none. Refusing to start beats listening on a port that
			// turns every client away, which reads from outside exactly like a
			// firewall problem.
			ENGINE_ERROR("the admission challenge could not be seeded, so this server can admit nobody.");
			return false;
		}

		// **One table, and it is `replication`'s.** This was written out here,
		// in `mono.unified_tests` and in `mono.studio`, and D00018 said
		// all three agreed - which was true of this one and the studio's and
		// not of the harness, whose own comment claimed it was duplicated from
		// here. Nothing in the build compared them. `DefaultReplicatedComponents`
		// is where the pairing lives now, and it carries the argument for every
		// row: which are written every tick and therefore observed, which are
		// written once by a script and therefore signed, and why getting one
		// wrong is silent in both directions.
		//
		// Still opt-in: a host declares these and may declare more. What is
		// gone is three chances to declare them differently.
		for (const engine::replication::ReplicatedComponent &component :
			 engine::replication::DefaultReplicatedComponents()) {
			Replication->Authority().Replicate(
				engine::core::Name(component.Name), component.Detection, component.Resource
			);

			// After `Replicate`, which is what declares the slot this names.
			for (const std::string_view tag : component.Suppressors)
				Replication->Authority().SuppressWhenTagged(
					engine::core::Name(component.Name), engine::core::Name(tag)
				);
		}

		// **The priority score, and it is the first thing ever to fill this
		// hook in.** `Authority::SetPriority` has existed since v0.4 with
		// nothing supplying it, so the rotation has been in sole charge and the
		// order a plain round robin - which is fine for a world that fits and
		// wrong for one that does not, because the thing a player is standing
		// next to updates no more often than the thing across the map.
		//
		// **The arithmetic is `replication`'s and the lookup is this
		// program's**, which is the division `SetPriority`'s own documentation
		// asks for: that module carries named components and has no idea which
		// of them is a position. `DistancePriority` supplies the falloff and the
		// guards; the two lambdas below are the part that knows what a
		// `scene::Transform` is.
		{
			engine::replication::DistancePriority score;

			score.Position = [this](engine::ecs::Entity entity, engine::core::Vector3 &out) {
				return PositionOf(entity, out);
			};

			// The middle of the falloff: scripts read these rows, so they go ahead
			// of the scenery of a cell that has just come into range, and stay
			// behind what is moving beside the player.
			score.Placeless = 0.5f;

			// A spawned character supplies the client's viewpoint. Until then,
			// `DistancePriority` falls back to round-robin scoring rather than
			// placing an unspawned client at the origin.
			score.Viewpoint = [this](engine::replication::ClientId client, engine::core::Vector3 &out) {
				return ViewpointOf(client, out);
			};

			// **What a client cannot see sorts below what it can**, and the
			// query is this program's for the reason the two above are: it
			// needs a broad phase and a game's idea of what occludes, and
			// neither is `replication`'s.
			//
			// Cast from the viewpoint towards the entity: anything the ray meets
			// noticeably nearer than the entity itself is between them. The
			// entity is hit by its own ray, which is why the comparison has a
			// margin rather than being "did it hit anything".
			score.Blocked = [this](engine::replication::ClientId client, engine::ecs::Entity entity) {
				engine::core::Vector3 eye;
				engine::core::Vector3 at;
				if (!ViewpointOf(client, eye) || !PositionOf(entity, at)) {
					return false;
				}

				const engine::core::Vector3 gap = at - eye;
				const float distance = gap.Magnitude();
				if (distance <= 0.01f) {
					return false;
				}

				// `Publishing` is non-null here because `PositionOf` answered,
				// and that is the only way it does.
				//
				// **The viewer's own body is passed through.** The viewpoint is
				// the centre of the character's root part, so a ray from it
				// starts inside that collider and its nearest hit is the root
				// at distance zero - which read as "blocked" for every entity
				// in the world. Triggers are volumes, not walls, and do not hide
				// anything either.
				std::array<engine::ecs::Entity, 2> viewer{};
				if (const auto found = Players.find(client.Index);
					found != Players.end() && found->second.Generation == client.Generation) {
					const engine::ecs::Entity model =
						engine::scene::CharacterOf(*Publishing, found->second.Instance);
					const auto *rig = Publishing->Get<engine::scene::Character>(model);
					viewer = {model, rig != nullptr ? rig->Root : engine::ecs::NULL_ENTITY};
				}
				engine::physics::PhysicsQueryParams filter;
				filter.Ignore = viewer;
				filter.Triggers = engine::physics::QueryTriggers::Exclude;
				const engine::core::Ray ray(eye, gap.Unit());
				const auto hit = engine::physics::Raycast(*Publishing, ray, distance, filter);

				// **A margin, because the entity is hit by its own ray.** Ten
				// centimetres is well inside anything a wall could be and well
				// outside the floating-point noise of a cast that lands on the
				// target's own surface.
				return hit.has_value() && hit->Owner != entity && hit->Distance < distance - 0.1f;
			};

			// **`ReplicatedFirst` outranks the distance in the *stream*, which
			// is half of what that container is for.** Roblox replicates it
			// ahead of the rest of the tree so a loading screen is up before the
			// world it covers arrives; here it was an ordinary root with an
			// ordinary score, so a screen in it landed somewhere in the middle
			// of the scene it was meant to hide. The other half is the join, and
			// no score reaches that - see `SetPreface` below.
			//
			// **Above the falloff's range rather than inside it.**
			// `DistancePriority` answers zero to one, so any number above one
			// sorts every one of its answers below this - and the starvation
			// rotation still outranks *this*, which is right: a value that has
			// waited its deadline goes first whatever it is about, or the
			// bound `AGENTS.md` calls "a bound rather than a hope" would stop
			// being one.
			//
			// **The walk up the tree runs only when the container holds
			// something.** `PublishFirst` is the service and whether it has a
			// child, read once per publish; an empty container covers nothing
			// but itself, and this hook runs per candidate per client.
			//
			// Named out here rather than inside the scorer because both hooks
			// below have to agree about it: one grants the rank and the other has
			// to recognise it in order to leave it alone.
			constexpr float REPLICATED_FIRST = 2.0f;
			Replication->Authority().SetPriority(
				[this, score](engine::replication::ClientId client, engine::ecs::Entity entity) {
					const bool first =
						Publishing != nullptr && PublishFirst.Service != engine::ecs::NULL_ENTITY &&
						(entity == PublishFirst.Service ||
						 (PublishFirst.Holds &&
						  engine::scene::InReplicatedFirst(*Publishing, entity, PublishFirst.Class)));
					return first ? REPLICATED_FIRST : score(client, entity);
				}
			);

			// **The occlusion raycast, asked only about the rows in
			// contention.** `SetPriorityRefinement` is consulted for what a
			// tick could carry rather than for every entity in the world, which
			// is the difference between two hundred casts a client and two
			// thousand. `Authority` clamps the answer to the score it was given,
			// so this can only ever push a row back.
			//
			// **`ReplicatedFirst` is exempt, exactly as it is in the score.**
			// Its rank is deliberately above everything the falloff can produce,
			// and a quarter of it is not - so demoting a loading screen because
			// a wall is in front of it would put the screen behind the world it
			// exists to hide.
			Replication->Authority().SetPriorityRefinement(
				[score](engine::replication::ClientId client, engine::ecs::Entity entity, float hint) {
					if (hint >= REPLICATED_FIRST) {
						return hint;
					}
					return score.Refine(client, entity, hint);
				}
			);

			// **And the same rule where a client actually meets it first, which
			// is the join and not the stream.** A score orders the values a
			// running world produces; a join is one `Save` chunked across ticks
			// in archetype order, and the line above has never touched it - so a
			// loading screen was ranked first for every tick after the moment it
			// was needed. `D00122`, and closing it is a second snapshot rather
			// than a cleverer score.
			//
			// **No world entry, unlike the score above.** `SetPreface` is handed
			// the store it is walking, exactly as `SetInterest` is and for the
			// same reason: it runs inside the snapshot build, and re-entering
			// the world from inside a walk of it would be entering it twice.
			Replication->Authority().SetPreface([](engine::ecs::Entity entity,
												   const engine::ecs::Store &store) {
				return engine::scene::ArrivesFirst(store, entity);
			});
			// A client's first scripts read `Players.LocalPlayer`, so the player
			// is in the first blob: its request for one is a message behind the
			// connection that carries it.
			Replication->Authority().SetJoinReady(
				[this](engine::replication::ClientId client, const engine::ecs::Store &store) {
					const auto [wait, first] = AwaitingPlayer.try_emplace(client.Index);
					if (first || wait->second.Generation != client.Generation)
						wait->second = {client.Generation, PollNow + PLAYER_WAIT_SECONDS};
					return PollNow >= wait->second.Until ||
						   engine::scene::PlayersOf(store) == engine::ecs::NULL_ENTITY;
				}
			);
			// And the parts nearest the joining player, so a large world arrives
			// around them first. See `Authority::SetJoinNearness`.
			Replication->Authority().SetJoinNearness(
				[this](
					engine::replication::ClientId client,
					engine::ecs::Entity entity,
					const engine::ecs::Store &store
				) {
					engine::ecs::Entity player = engine::ecs::NULL_ENTITY;
					if (const auto found = Players.find(client.Index);
						found != Players.end() && found->second.Generation == client.Generation)
						player = found->second.Instance;
					return engine::scene::DistanceFromPlayer(store, player, entity);
				},
				engine::scene::JOIN_NEARBY_ENTITIES
			);
		}

		// Transport admission alone creates no player. Repeated fresh requests
		// return the assigned player without spawning another character.
		AdmitFresh = [this](engine::replication::ClientId client, uint64_t attempt) {
			engine::game::PortalSessionMessage response;
			response.Kind = engine::game::PortalSessionKind::Refused;
			response.Attempt = attempt;
			response.World = Worlds().NameOf(PrimaryWorld).Text();
			response.Diagnostic = "fresh player admission is unavailable";
			const uint64_t peer = (uint64_t(client.Generation) << 32) | (uint64_t(client.Index) + 1);
			if (PortalLeases.Reserved(peer, PollNow)) {
				response.Diagnostic = "this connection already reserved a transferred player";
				ReplyToAdmission(client, engine::game::EncodePortalSession(response));
				return;
			}
			const auto key = Replication->IdentityOf(client);
			if (WaitForReturning(client, attempt)) return;
			Worlds().Enter(PrimaryWorld, [this, client, &response, &key](engine::ecs::Store &store) {
				const auto assigned = Players.find(client.Index);
				if (assigned != Players.end()) {
					if (assigned->second.Generation == client.Generation &&
						store.Alive(assigned->second.Instance)) {
						response.Kind = engine::game::PortalSessionKind::Ready;
						response.Player = assigned->second.Instance;
					}
					return;
				}

				if (Players.size() >= Settings.MaximumClients) {
					response.Diagnostic = "the server is full";
					return;
				}

				// A service-free world cannot admit a player. It may be intentionally
				// hosted for simulation, so absence of `Players` is not warned here.
				if (engine::scene::PlayersOf(store) == engine::ecs::NULL_ENTITY) {
					return;
				}

				// Named for the slot rather than for anything the client said.
				// A name a client chose is a field of an inbound message, and
				// this one ends up in the world tree where scripts index by it.
				const std::string name = "Player" + std::to_string(client.Index + 1);
				const engine::ecs::Entity player =
					engine::scene::AddPlayer(store, name, false, key ? engine::game::UserIdOf(*key) : 0);
				if (player == engine::ecs::NULL_ENTITY) {
					// **A world at `Players.MaxPlayers` is the case worth
					// saying out loud.** The transport admitted the socket -
					// `ListenerSettings::MaximumClients` is a different number
					// and a different question - so a silent return here is a
					// connected client watching a world it can never enter,
					// with nothing anywhere saying why.
					ENGINE_WARN_EVERY(
						1.0, "server: '{}' got no player - the world is full or has no Players", name
					);
					return;
				}

				Players[client.Index] = Occupant{player, client.Generation};
				CellInterest::Welcome(store, player);

				// **And a body, which is the other half of admitting somebody.**
				// A `Player` with no character is a row in a service that nothing
				// draws and nothing can move - every world this repository shipped
				// before now was in exactly that state, so `--listen` produced a
				// scene a client could watch and never enter.
				//
				// Ownership of the root goes to this player inside `LoadCharacter`,
				// which is what makes the client's own movement authoritative and
				// nobody else's.
				// **The player's own interface, copied from the world's
				// template.** `StarterGui` is a template and what a player sees
				// is their copy - see `script::ResetPlayerGui`, which also carries
				// why a `ResetOnSpawn = false` collector survives a death. The
				// copies are ordinary world content on this authority, so they
				// replicate to exactly one client: `SetInterest` above hides
				// what is under a player from everybody else.
				//
				// **Before the character, not after.** A `ScreenGui` a script
				// reaches for from a spawn handler has to exist by the time the
				// handler runs, and `LoadCharacter` is what a game hangs that
				// handler on.
				(void)engine::script::ResetPlayerGui(store, player);

				// **Unless the game says it spawns its own occupants.**
				// `Players.CharacterAutoLoads` is what a lobby sets to false,
				// and a host that ignored it would hand everybody a body the
				// game then has to destroy - which is a frame of a character
				// standing in the world before a script can stop it.
				//
				// The same flag is what `scene::UpdateRespawns` reads for every
				// life after this one, so the join and the respawn are one
				// decision rather than two that can disagree.
				const engine::scene::PlayersServiceComponent *settings =
					store.Get<engine::scene::PlayersServiceComponent>(engine::scene::PlayersOf(store));
				if (settings != nullptr && !settings->CharacterAutoLoads) {
					ENGINE_INFO("server: {} joined without a body - CharacterAutoLoads is off", name);
				} else if (engine::scene::LoadCharacter(store, player) == engine::ecs::NULL_ENTITY &&
						   !store.Has<engine::scene::ShardBirth>(player)) {
					ENGINE_WARN("server: '{}' has no character - the world has no Workspace", name);
				}

				response.Kind = engine::game::PortalSessionKind::Ready;
				response.Player = player;

				ENGINE_INFO("server: {} joined as '{}'", name, Worlds().NameOf(PrimaryWorld).Text());
			});

			ReplyToAdmission(client, engine::game::EncodePortalSession(response));
		};

		Replication->OnUserMessage([this](
									   engine::replication::ClientId client,
									   std::span<const std::byte> payload
								   ) {
			// One that stands by for a player has to go on without a world.
			if (ReceiveShardFollow(client, payload)) return;
			// The first thing a client says is who it plays, if anybody. Whatever it
			// is gets its answer below, before the next publish.
			AwaitingPlayer.insert_or_assign(client.Index, PlayerWait{client.Generation, 0.0});
			if (ReceivePlayerPresentation(client, payload)) return;
			if (const auto caller = Players.find(client.Index);
				caller != Players.end() && caller->second.Generation == client.Generation) {
				bool remote = false;
				Worlds().Enter(
					PrimaryWorld,
					[&remote, payload, sender = caller->second.Instance](engine::ecs::Store &store) {
						remote = engine::script::AcceptRemoteEvent(store, payload, sender);
					}
				);
				if (remote) return;
			}
			engine::game::PortalSessionMessage admission;
			if (engine::game::DecodePortalSession(payload, admission)) {
				if (admission.Kind == engine::game::PortalSessionKind::Fresh) {
					AdmitFresh(client, admission.Attempt);
				} else if (admission.Kind == engine::game::PortalSessionKind::Proceed ||
						   admission.Kind == engine::game::PortalSessionKind::Refused) {
					ProceedThroughPortal(client, admission);
				} else if (admission.Kind == engine::game::PortalSessionKind::Resume ||
						   admission.Kind == engine::game::PortalSessionKind::Commit) {
					ResumePortalSession(client, admission);
				} else if (admission.Kind == engine::game::PortalSessionKind::Approach) {
					Viewers.insert_or_assign(client.Index, Viewer{client.Generation, admission});
					NextViewerSurvey = 0.0;
				} else {
					engine::game::PortalSessionMessage refusal;
					refusal.Kind = engine::game::PortalSessionKind::Refused;
					refusal.Attempt = admission.Attempt;
					refusal.Diagnostic = "portal session request is not available";
					ReplyToAdmission(client, engine::game::EncodePortalSession(refusal));
				}
				return;
			}
			if (std::string locale; engine::game::DecodeViewerLocale(payload, locale)) {
				const auto assigned = Players.find(client.Index);
				if (assigned == Players.end() || assigned->second.Generation != client.Generation) return;
				Worlds().Enter(
					PrimaryWorld, [player = assigned->second.Instance, &locale](engine::ecs::Store &store) {
						(void)engine::scene::SetPlayerLocale(store, player, locale);
					}
				);
				return;
			}
			engine::script::TextChatSendRequest chat;
			if (engine::game::DecodeTextChatSend(payload, chat)) {
				// The sender is the player this connection owns, never a name
				// in the payload. Fan-out happens with the motion samples.
				const auto assigned = Players.find(client.Index);
				if (assigned == Players.end() || assigned->second.Generation != client.Generation) return;
				const engine::ecs::Entity sender = assigned->second.Instance;
				Worlds().Enter(PrimaryWorld, [sender, &chat](engine::ecs::Store &store) {
					engine::script::ReachTextChat(store).Fanout = true;
					(void)engine::script::SubmitTextChat(store, sender, chat.Channel, chat.Text);
				});
				return;
			}
			engine::scene::ToolActivationRequest use;
			if (engine::game::DecodeToolActivation(payload, use)) {
				const auto assigned = Players.find(client.Index);
				if (assigned == Players.end() || assigned->second.Generation != client.Generation) return;
				Worlds().Enter(
					PrimaryWorld, [sender = assigned->second.Instance, &use](engine::ecs::Store &store) {
						(void)engine::scene::AcceptToolActivation(store, sender, use);
					}
				);
				return;
			}
			if (std::vector<engine::physics::LimbPose> pose; engine::game::DecodeLimbPose(payload, pose)) {
				const auto assigned = Players.find(client.Index);
				if (assigned == Players.end() || assigned->second.Generation != client.Generation) return;
				Worlds().Enter(
					PrimaryWorld, [player = assigned->second.Instance, &pose](engine::ecs::Store &store) {
						const auto *rig =
							store.Get<engine::scene::Character>(engine::scene::CharacterOf(store, player));
						if (rig != nullptr) (void)engine::physics::ReportLimbPose(store, rig->Humanoid, pose);
					}
				);
				return;
			}
			engine::game::TeleportClaim claim;
			if (engine::game::DecodeTeleportClaim(payload, claim)) {
				ClaimTeleport(client, claim);
				return;
			}
			if (!payload.empty() &&
				payload.front() == static_cast<std::byte>(engine::game::PlayMessage::TeleportRequest)) {
				const auto assigned = Players.find(client.Index);
				const bool owns =
					assigned != Players.end() && assigned->second.Generation == client.Generation;
				std::optional<std::vector<std::byte>> reply;
				Worlds().Enter(PrimaryWorld, [&](engine::ecs::Store &store) {
					reply = engine::game::AnswerTeleportRequest(
						RuntimeOf(PrimaryWorld),
						store,
						owns ? assigned->second.Instance : engine::ecs::NULL_ENTITY,
						payload
					);
				});
				if (reply) (void)Replication->SendTo(client, *reply, PollNow);
				return;
			}

			if (ContentLink != nullptr) {
				ContentLink->Receive(client, payload, PollNow);
			} else if (engine::game::ContentRouteRequest asked;
					   engine::game::DecodeContentRequest(payload, asked)) {
				// With nothing to relay the answer is no, rather than a silence the
				// client waits out and reads as a server that is down.
				(void)Replication->SendTo(
					client,
					engine::game::EncodeContentRefusal(engine::game::ContentRefusal{.Ticket = asked.Ticket}),
					PollNow
				);
			}
		});

		Replication->OnAdmitted([this](engine::replication::ClientId client) {
			// Apply the world delay before the join notice and first snapshot are
			// sent. A service-free world has no Player row but still uses this value.
			Replication->SetSimulatedLatency(
				client, Worlds().SettingsOf(PrimaryWorld).GlobalSimulatedNetworkLatency
			);

			// **Where content is, said once at admission and outside the world.**
			// It is per-client - the grant names this session - so it cannot be
			// replicated, and it is nothing to do with whether the world had a
			// `Players` service to put anybody in. In relay mode it names no
			// origin - there is nowhere to point a client at - and still carries
			// the publisher key, because relayed bytes are verified too.
			OfferContentDirectory(client);
		});

		// **And destroyed when they leave, which is what makes the reclaim
		// fire.** `scene.ownership` gives back every body owned by an entity
		// that is no longer alive; destroying the player is what makes that
		// entity not alive. Leaving it behind would be a body owned for ever by
		// somebody who has gone.
		Replication->OnDropped([this](engine::replication::ClientId client) {
			AwaitingPlayer.erase(client.Index);
			if (Following) Following->Forget(client);
			Viewers.erase(client.Index);
			std::erase_if(PlayerPresentations, [client](const auto &peer) { return peer->Client == client; });
			const auto departure = PortalDepartures.find(client.Index);
			if (departure != PortalDepartures.end() && departure->second.Client == client) {
				Worlds().Enter(PrimaryWorld, [&](engine::ecs::Store &store) {
					(void)engine::script::CancelPortalPlayerTransfer(
						store, departure->second.Request.Claim.Transfer, "source client disconnected"
					);
				});
				PortalDepartures.erase(departure);
			}
			const auto approaches = PortalApproaches.find(client.Index);
			if (approaches != PortalApproaches.end())
				std::erase_if(approaches->second, [client](const PortalApproach &approach) {
					return approach.Client == client;
				});
			PortalLeases.Drop((uint64_t(client.Generation) << 32) | (uint64_t(client.Index) + 1));
			const auto reply = AdmissionReplies.find(client.Index);
			if (reply != AdmissionReplies.end() && reply->second.Client == client) {
				AdmissionReplies.erase(reply);
			}
			if (ContentLink != nullptr) {
				// **Before the player, because a slot is reused immediately.** A
				// relay session left behind would hand the next client on this slot
				// the previous one's allowance, and a half-sent group nobody is
				// waiting for.
				ContentLink->Forget(client);
			}

			const auto found = Players.find(client.Index);
			if (found == Players.end() || found->second.Generation != client.Generation) {
				return;
			}

			const engine::ecs::Entity player = found->second.Instance;
			Players.erase(found);

			// **And where they were standing, which is a second map keyed on
			// the same slot.** A slot is reused the moment somebody else joins,
			// and `Viewpoint::Generation` is what stops the new client
			// inheriting it - but an entry left behind is one the next client on
			// this slot sorts by until its own first tick lands, which is a
			// world ordered by where a stranger stood.
			ForgetClientViewpoint(client);

			Worlds().Enter(PrimaryWorld, [player](engine::ecs::Store &store) {
				// It is on its way to another shard, which lets it go in time.
				if (!engine::scene::IsHere(store, player)) return;
				// A neutral move under the current possession, which also stops
				// any portal forwarding this player still had open.
				engine::game::MoveInput stop;
				stop.PossessionRevision = engine::scene::PossessionRevisionOf(store, player);
				(void)engine::game::ApplyMoveInput(store, player, stop);
				(void)engine::scene::RemoveCharacter(store, player);
				store.DestroyInstance(player);
			});
		});

		// **Who may write what, and it is the only thing between a client's
		// delta and this world.** The predicate is the division
		// `SetOwnership` asks for: that module carries entity handles and has
		// no idea what a player is, and this is the part that knows a
		// `NetworkOwner` names one.
		//
		// Absent means the server owns it, so an unowned entity refuses - which
		// is every entity in every world this repository ships until a script
		// hands one over.
		Replication->Authority().SetOwnership([this](
												  engine::replication::ClientId client,
												  engine::ecs::Entity entity,
												  const engine::ecs::Store &store
											  ) {
			const auto found = Players.find(client.Index);
			if (found == Players.end() || found->second.Generation != client.Generation) {
				return false;
			}

			// The world it was handed, not one this looks up: `ApplySubmitted`
			// runs inside a world the host has already entered.
			//
			// A character is moved from its player's intent, so its owner has no
			// place to claim for it.
			return engine::scene::NetworkOwnerOf(store, entity) == found->second.Instance &&
				   !store.Has<engine::scene::CharacterRoot>(entity) &&
				   !store.Has<engine::scene::CharacterHold>(entity);
		});
		// An owner says where its bodies are and how they move, and nothing else
		// about them. `OwnedState` judges what it says.
		Replication->Authority().SetSubmittable(
			{engine::core::Name("scene.Transform"), engine::core::Name("scene.Motion")}
		);

		// **What a client may be *shown*, which until v0.15 was everything.**
		// `ServiceComponent::Scope` had said since v0.7 that
		// `ServerScriptService` and `ServerStorage` are the server's, it
		// round-tripped through save files, it showed in the properties panel -
		// and nothing read it, so a game's server scripts and its unreleased
		// content went down the wire to every client that joined.
		//
		// **Two rules, and they are different questions.** Scope is per world: a
		// server-scoped service is hidden from *every* client and the answer does
		// not depend on who is asking. Ownership of a player's own subtree is per
		// client: `Players` is `Shared` because both halves need the list of who
		// is connected, and what is under one player's row is that player's
		// alone - a second client shown somebody else's `PlayerGui` gets an
		// interface it cannot interact with.
		//
		// **The rules live in `scene` and the plumbing lives here**, which is the
		// same split `SetOwnership` makes one block up: `mono.engine/replication`
		// does not depend on `scene` and must not, because the wire's job is to
		// move components and it has no business knowing what a service is.
		Replication->Authority().SetInterestBatch([this](
													  engine::replication::ClientId client,
													  const engine::ecs::Store &,
													  std::span<const engine::ecs::Entity> candidates,
													  std::span<uint8_t> accepted
												  ) {
			// **One client lookup for the whole batch.** A forgotten or recycled
			// slot may still see public rows, but never any descendant of a
			// `Player`; generation is the proof that the slot still names this
			// connection.
			const auto occupant = Players.find(client.Index);
			const engine::ecs::Entity player =
				occupant != Players.end() && occupant->second.Generation == client.Generation
					? occupant->second.Instance
					: engine::ecs::NULL_ENTITY;

			static const std::vector<engine::scene::ClientVisibilityException> none;
			const auto &exceptions = Visibility ? Visibility->Exceptions : none;
			size_t exception = 0;
			for (size_t index = 0; index < candidates.size(); index++) {
				const uint64_t entityId = candidates[index].Id;
				while (exception < exceptions.size() && exceptions[exception].EntityId < entityId) {
					exception++;
				}

				uint8_t visible = 1;
				if (exception < exceptions.size() && exceptions[exception].EntityId == entityId) {
					using engine::scene::ClientVisibilityExceptionKind;
					const auto &entry = exceptions[exception];
					switch (entry.Kind) {
					case ClientVisibilityExceptionKind::Hidden:
						visible = 0;
						break;
					case ClientVisibilityExceptionKind::RequirePlayer:
						visible = player != engine::ecs::NULL_ENTITY;
						break;
					case ClientVisibilityExceptionKind::OwnerOnly:
						visible = player != engine::ecs::NULL_ENTITY && entry.Owner == player;
						break;
					}
				}
				accepted[index] = visible;
			}
			if (Cells) Cells->Narrow(client, candidates, accepted);
			if (TerrainEdits) {
				const bool plays = player != engine::ecs::NULL_ENTITY;
				TerrainEdits->Narrow(plays ? TerrainViewerOf(client) : TERRAIN_VISITOR, candidates, accepted);
			}
			if (Region && player == engine::ecs::NULL_ENTITY) {
				const auto viewer = Viewers.find(client.Index);
				if (viewer != Viewers.end() && viewer->second.Generation == client.Generation)
					Region->Narrow(candidates, accepted);
			}
		});

		// A delta is the third reader of the dirty bits, so the components that
		// travel *and change every tick* have to be observed or nothing ever
		// looks changed. The two above are signed instead - a hash of a value
		// that moves every tick is a pass over the world to learn what a bit
		// already knew.
		Worlds().Enter(PrimaryWorld, [](engine::ecs::Store &store) {
			store.Observe<engine::scene::Transform>();
			store.Observe<engine::scene::Motion>();
		});

		// Both transports prove the same key, which the destination lease route pins.
		Identity = engine::assets::SigningKey::FromSeed(seed);
		if (!Identity) return false;
		Replication->SetIdentity(&*Identity);
		ENGINE_INFO(
			"replication identity {} ({})",
			Identity->Public().ToHex(),
			Settings.IdentityKey.empty() ? "ephemeral" : "configured"
		);

		if (!Worlds().IsRemote(PrimaryWorld)) {
			auto durability = Settings.DataStoreRoot.empty()
								  ? engine::script::PortalTransferDurability::Disabled
								  : engine::script::PortalTransferDurability::RequirePrepareCommit;
			if (durability == engine::script::PortalTransferDurability::RequirePrepareCommit &&
				!LoadPortalJournal(
					PortalJournalPath(Settings, Worlds().NameOf(PrimaryWorld)), DurablePortalTransferDecisions
				)) {
				ENGINE_ERROR(
					"could not recover portal transfer journal '{}'",
					PortalJournalPath(Settings, Worlds().NameOf(PrimaryWorld)).string()
				);
				return false;
			}
			if (durability == engine::script::PortalTransferDurability::RequirePrepareCommit &&
				!CompactPortalJournal(
					PortalJournalPath(Settings, Worlds().NameOf(PrimaryWorld)), DurablePortalTransferDecisions
				)) {
				ENGINE_ERROR("could not compact portal transfer journal");
				return false;
			}
			if (durability == engine::script::PortalTransferDurability::Disabled)
				ENGINE_WARN("portal transfers are disabled because --datastore-root was not configured");
			const auto endpoint =
				Worlds().OpenPresentation(PrimaryWorld, engine::core::Name("portal-sessions"));
			if (endpoint.Status != engine::world::PresentationStatus::Ok) return false;
			PortalSessionEndpoint = endpoint.Address;
			if (!OpenShardClients()) return false;
			bool configured = false;
			Worlds().Enter(PrimaryWorld, [&](engine::ecs::Store &store, engine::ecs::Scheduler &scheduler) {
				configured = engine::script::ConfigurePortalTransfers(
					store, endpoint.Address.Session, true, durability
				);
				if (configured) engine::script::RegisterTeleportAdmission(scheduler);
			});
			if (!configured) {
				ENGINE_ERROR("listening world could not configure authenticated portal transfers");
				return false;
			}
			bool restored = true;
			if (durability == engine::script::PortalTransferDurability::RequirePrepareCommit)
				Worlds().Enter(PrimaryWorld, [&](engine::ecs::Store &store) {
					for (const auto &record : DurablePortalTransferDecisions)
						if (record.Outcome == PortalJournalOutcome::Commit)
							restored &= engine::script::RestorePortalTransferDecision(store, record.Decision);
				});
			if (!restored) {
				ENGINE_ERROR("portal transfer journal could not restore its sealed source decisions");
				return false;
			}
			if (durability == engine::script::PortalTransferDurability::RequirePrepareCommit &&
				!FlushPortalTransferDecisions()) {
				ENGINE_ERROR("portal transfer journal does not match the restored source snapshot");
				return false;
			}
		}
		ENGINE_INFO(
			"replication listening on {} over {}",
			Socket->Local().Text(),
			engine::net::Describe(streaming.Wire)
		);
		return BeginPresentationProducer();
	}

	engine::script::Runtime *Server::RuntimeOf(engine::world::WorldId world) {
		for (const auto &[id, runtime] : Runtimes) {
			if (id == world) {
				return runtime.get();
			}
		}
		return nullptr;
	}

	void Server::SurveyVisibility(engine::ecs::Store &store) {
		ENGINE_PROFILE_CAT("Server::SurveyVisibility", engine::core::ProfileCategory::Network);

		if (!Visibility) Visibility = std::make_unique<engine::scene::ClientVisibilitySurvey>();
		if (Settings.GamePath.empty()) {
			*Visibility = {};
			return;
		}
		ENGINE_DELTA("server.visibility.survey");
		(void)engine::scene::RefreshClientVisibility(store, *Visibility);
	}

	void Server::SurveyCells(engine::ecs::Store &store) {
		if (!Cells) Cells = std::make_unique<CellInterest>();
		std::vector<CellViewer> viewers;
		viewers.reserve(Players.size());
		for (const auto &[slot, occupant] : Players) {
			const engine::replication::ClientId client{slot, occupant.Generation};
			viewers.push_back(
				{client, occupant.Instance, Replication->Authority().StatusOf(client).Behind != 0}
			);
		}
		Cells->Prepare(store, viewers, store.Time().Tick);
		Cells->WritePasses(store, viewers, Replication->Authority());
	}

	void Server::SurveyTerrainEdits(engine::ecs::Store &store) {
		if (!TerrainEdits) TerrainEdits = std::make_unique<engine::scene::TerrainInterest>();
		std::vector<engine::scene::TerrainInterest::Viewer> viewers{{TERRAIN_VISITOR, {}}};
		for (const auto &[slot, occupant] : Players) {
			const engine::replication::ClientId client{slot, occupant.Generation};
			viewers.push_back(
				{TerrainViewerOf(client),
				 occupant.Instance,
				 Replication->Authority().StatusOf(client).Streaming}
			);
		}
		TerrainEdits->Prepare(store, viewers);
	}

	void Server::SurveyViewers(engine::ecs::Store &store, double nowSeconds) {
		// Who got a player looks on from inside.
		std::erase_if(Viewers, [&](const auto &viewer) {
			const auto player = Players.find(viewer.first);
			return player != Players.end() && player->second.Generation == viewer.second.Generation;
		});
		// Cells bound the viewers of a streamed world.
		if (Viewers.empty() || (Cells && Cells->Active())) {
			Region.reset();
			return;
		}
		if (Region && nowSeconds < NextViewerSurvey) return;
		NextViewerSurvey = nowSeconds + 0.25;
		if (!Region) Region = std::make_unique<ViewerRegion>();
		Region->Survey(store);
	}

	void Server::AnswerViewers(double nowSeconds) {
		using namespace engine;
		const float reach = Region && Region->Cut() ? ViewerRegion::RANGE : 0.0f;
		for (auto &[index, viewer] : Viewers) {
			if (viewer.Told == reach) continue;
			game::PortalSessionMessage answer = viewer.Asked;
			answer.Reach = reach;
			if (Replication->SendTo(
					{index, viewer.Generation}, game::EncodePortalSession(answer), nowSeconds
				))
				viewer.Told = reach;
		}
	}

	bool Server::OpenCells(engine::world::WorldId world) {
		const std::string place = PlaceOf(Worlds().NameOf(world));
		engine::delivery::DeliverySettings settings;
		settings.Sources = ConfiguredContentSources();
		if (const auto key = engine::assets::PublicKey::FromHex(Settings.ContentPublisherKey))
			settings.Publisher = *key;
		return OpenStreamedCells(Worlds(), world, place, settings);
	}

	bool Server::PositionOf(engine::ecs::Entity entity, engine::core::Vector3 &out) const {
		// **The store the publish is already inside, not a fresh entry into it.**
		// This is asked once per candidate per client, so on a full server it is
		// the most-called function in the process - and `Universe::Enter` is a
		// world lookup, a thread check, a rebind and two indirect calls before
		// it reaches the component. Reading `Publishing` is the same store by
		// the same pointer the caller above already holds.
		if (Publishing == nullptr) {
			return false;
		}

		const auto *placement = Publishing->Get<engine::scene::Transform>(entity);
		if (placement == nullptr) {
			return false;
		}

		out = placement->Frame.Position;
		return true;
	}

	bool Server::ViewpointOf(engine::replication::ClientId client, engine::core::Vector3 &out) const {
		const auto found = Viewpoints.find(client.Index);

		// **The generation is checked, not just the slot.** A slot is reused
		// when a client leaves and another joins, so keying on the index alone
		// would hand the new client the old one's viewpoint - and it would sort
		// *its* world by where somebody else had been standing.
		if (found == Viewpoints.end() || found->second.Generation != client.Generation) {
			return false;
		}
		out = found->second.At;
		return true;
	}

	void Server::ApplyMove(
		engine::replication::ClientId client, const engine::game::MoveInput &move, uint64_t inputTick
	) {
		const auto found = Players.find(client.Index);
		if (found == Players.end() || found->second.Generation != client.Generation) {
			// A move from a connection this server has no player for. Ordinary
			// during the tick between a drop and the next poll, so it is
			// dropped without a count.
			return;
		}

		const engine::ecs::Entity player = found->second.Instance;

		// **The write itself is `game`'s**, because the studio applies the same
		// move from a `PlayLink` with no socket in the middle - two copies of
		// "which field does a move touch" is the shape that drifts, and drifts
		// first in the editor.
		Worlds().Enter(PrimaryWorld, [this, player, &move, inputTick](engine::ecs::Store &store) {
			if (Following && !TakesInput(store, player, inputTick)) return;
			(void)engine::game::ApplyMoveInput(store, player, move, inputTick);
		});
	}

	void Server::ApplyInputs() {
		for (const auto &submission : Replication->Inputs()) {
			for (const engine::replication::Input &input : submission.Inputs) {
				engine::game::MoveInput move;
				if (engine::game::DecodeMoveInput(input.Bytes, move)) {
					ApplyMove(submission.Client, move, input.Tick);
					continue;
				}
				Dropped++;
			}
		}
	}

	void Server::UpdateClientViewpoints() {
		if (Players.empty()) {
			return;
		}

		// **One world entry for every client rather than one each.** Entering a
		// world takes it - `PositionOf` pays that cost per candidate and says
		// so - and this runs every tick for every connection, where the walk
		// inside is a component read per player.
		Worlds().Enter(PrimaryWorld, [this](engine::ecs::Store &store) {
			for (const auto &[slot, occupant] : Players) {
				// **The character's root and not the `Player` instance.** A
				// player is a row in a service and has no position at all; what
				// a client is looking *from* is the body it was given, which is
				// what `scene::CharacterOf` answers and what moves.
				const engine::ecs::Entity character = engine::scene::CharacterOf(store, occupant.Instance);
				if (character == engine::ecs::NULL_ENTITY) {
					// Between a join and a spawn, and between a death and a
					// respawn. A client with no entry scores everything the
					// same, which is the round robin and the honest answer -
					// rather than sorting its world by wherever its corpse fell.
					ForgetClientViewpoint(engine::replication::ClientId{slot, occupant.Generation});
					continue;
				}

				const auto *placement = store.Get<engine::scene::Transform>(character);
				if (placement == nullptr) {
					continue;
				}

				// **The root's origin and not the eye.** Where a client's
				// *camera* is depends on its zoom and its pitch, and neither
				// crosses the wire - the camera script runs on whichever host
				// is looking. The body is what the server knows,
				// it is within a couple of metres of the eye in every camera
				// mode, and the score it feeds is a falloff over tens of metres.
				SetClientViewpoint(
					engine::replication::ClientId{slot, occupant.Generation}, placement->Frame.Position
				);
			}
		});
	}

	void Server::SetClientViewpoint(engine::replication::ClientId client, const engine::core::Vector3 &at) {
		if (!client.IsValid()) {
			return;
		}
		Viewpoints[client.Index] = Viewpoint{at, client.Generation};
	}

	void Server::ForgetClientViewpoint(engine::replication::ClientId client) {
		const auto found = Viewpoints.find(client.Index);
		if (found != Viewpoints.end() && found->second.Generation == client.Generation) {
			Viewpoints.erase(found);
		}
	}

	engine::net::Endpoint Server::ListeningOn() const {
		return Socket == nullptr ? engine::net::Endpoint{} : Socket->Local();
	}

	void Server::PrintStartupBanner() {
		const engine::net::Endpoint bound = ListeningOn();
		if (!bound.IsValid()) {
			ENGINE_INFO("server: not listening (pass --listen to serve clients)");
			return;
		}
		const std::string name =
			Settings.SessionName.empty() ? std::string("atomic server") : Settings.SessionName;
		const std::string detail = Settings.GamePath.empty()
									   ? std::string()
									   : std::filesystem::path(Settings.GamePath).stem().string();
		ENGINE_INFO(
			"server '{}'{} listening on {} ({}, {:.1f} Hz)",
			name,
			detail.empty() ? std::string() : " - " + detail,
			bound.Text(),
			engine::net::Describe(Settings.Transport),
			Settings.TickRate
		);
		for (const engine::net::Endpoint &address : engine::net::Endpoint::LocalAddresses()) {
			engine::net::Endpoint reachable = address;
			reachable.Port = bound.Port;
			ENGINE_INFO("  connect: {}", reachable.Text());
		}
		if (Settings.Advertise) {
			ENGINE_INFO("  discovery: announcing on the local subnet");
		}
		if (!Settings.RendezvousAddress.empty()) {
			ENGINE_INFO("  discovery: rendezvous {}", Settings.RendezvousAddress);
		}
		if (!Settings.Advertise && Settings.RendezvousAddress.empty()) {
			ENGINE_INFO("  discovery: manual only (no --advertise or --rendezvous)");
		}
	}

	bool Server::BeginAnnouncing() {
		if (!Settings.Advertise && Settings.RendezvousAddress.empty()) {
			return true;
		}
		if (Socket == nullptr) {
			// Nothing to announce. A server that broadcast a port it never
			// bound would send every client somewhere nothing is listening,
			// which reads from the other end as a firewall problem.
			ENGINE_WARN("--advertise and --rendezvous need --listen; nothing is being announced.");
			return true;
		}

		std::optional<network::SessionKey> key;
		if (!Settings.SessionSecret.empty()) {
			// Hex when it is exactly that, words otherwise. A person who was
			// given words types words, and a launcher that generated a key
			// passes the key.
			key = network::SessionKey::FromText(Settings.SessionSecret);
			if (!key) {
				key = network::SessionKey::FromPassphrase(Settings.SessionSecret);
			}
			if (!key) {
				ENGINE_ERROR("--session-key is neither 64 hex characters nor a passphrase.");
				return false;
			}
		}

		Announcement.Session = network::SessionId::Draw();
		if (!Announcement.Session.IsValid()) {
			ENGINE_ERROR("no entropy for a session id, so this server cannot be announced.");
			return false;
		}
		Announcement.Use = network::Purpose::Game;
		Announcement.Admits = key ? network::Access::Private : network::Access::Public;
		Announcement.Protocol = engine::replication::PROTOCOL_VERSION;
		// **What this server answers, said in the advert.** A client that finds
		// a datagram-only server this way opens on the datagram wire and never
		// pays the refusal round trip; one that trusts a wrong row pays it and
		// falls back exactly as it would have.
		Announcement.Transports = Settings.Transport;
		// The port that was bound rather than the one that was asked for:
		// `--listen 0` binds an ephemeral one. The address is left as the
		// socket has it - usually the wildcard - because the browser at the
		// other end resolves that against where the datagram came from, which
		// is the one route known to work. `network::Listing::Dial`.
		Announcement.At = Socket->Local();
		Announcement.Name =
			Settings.SessionName.empty() ? std::string("atomic server") : Settings.SessionName;
		Announcement.Detail = Settings.GamePath.empty()
								  ? std::string()
								  : std::filesystem::path(Settings.GamePath).stem().string();
		Announcement.PeerLimit =
			static_cast<uint16_t>(engine::replication::ListenerSettings{}.MaximumClients);

		network::PresenceSettings presence;
		presence.Announce = Settings.Advertise;
		// A dedicated server does not browse. It has nothing to look for and a
		// listener on the well-known port would be a port it did not need to
		// take.
		presence.Discover = false;
		presence.RendezvousAddress = Settings.RendezvousAddress;
		presence.Protocol = engine::replication::PROTOCOL_VERSION;
		presence.Use = network::Purpose::Game;

		// **The listening socket, not a socket of its own.** A router's NAT
		// mapping belongs to a port: a hole punched on some other socket leaves
		// this one exactly as unreachable as it was, so the rendezvous traffic
		// has to travel over the port clients will connect to. The listener
		// drains that socket and hands anything foreign back here.
		Discovery = network::Presence::Open(presence, Announcement, std::move(key), Socket.get());
		if (Replication != nullptr) {
			Replication->SetForeign(
				[this](std::span<const std::byte> datagram, const engine::net::Endpoint &from) {
					return Discovery != nullptr && Discovery->Deliver(datagram, from, DiscoveryNow);
				}
			);
		}
		if (Discovery->Fault() != network::PresenceFault::None) {
			// Recorded rather than fatal. A machine with no route to the subnet
			// broadcast address still wants its rendezvous registration, and a
			// server that refused to start over discovery would be refusing
			// over a feature nobody asked to be essential.
			ENGINE_WARN("discovery: {}", network::Describe(Discovery->Fault()));
		}
		if (Discovery->Announcing()) {
			ENGINE_INFO(
				"announcing session {} ({}) on the local subnet",
				Announcement.Session.Text(),
				network::Describe(Announcement.Admits)
			);
		}
		if (Discovery->Rendezvousing()) {
			ENGINE_INFO(
				"registering session {} with {}", Announcement.Session.Text(), Settings.RendezvousAddress
			);
		}
		return true;
	}

	void Server::ServeDiscovery(double nowSeconds) {
		if (Discovery == nullptr) {
			return;
		}

		// The clock the foreign-datagram handler reads. It is set here, before
		// `Listener::Poll` runs in the same tick, so a rendezvous message
		// routed out of that drain is stamped with this tick's time rather than
		// the previous one's.
		DiscoveryNow = nowSeconds;

		// The count changes as people join and leave, and it is the one field
		// somebody reads before deciding to click. Set every tick and sent on
		// the beacon's own interval, so a server whose count churns does not
		// broadcast every tick.
		const auto peers = static_cast<uint16_t>(Replication == nullptr ? 0 : Replication->Count());
		if (peers != Announcement.Peers) {
			Announcement.Peers = peers;
			Discovery->SetAdvert(Announcement);
		}
		Discovery->Pump(nowSeconds);
	}

	void Server::UpdateWorldLifecycle(double nowSeconds) {
		// **Off is the default and the check is first**, so a server nobody
		// asked for this costs one comparison a tick and behaves exactly as it
		// did - which is what keeps `just determinism` and `just replay-check`
		// comparing the program they were written against.
		if (Settings.IdleCloseSeconds <= 0.0) {
			return;
		}

		for (const engine::world::WorldId world : Worlds().Worlds()) {
			// A world somebody else hosts is somebody else's to suspend.
			if (Worlds().IsRemote(world)) {
				continue;
			}

			engine::world::LifecycleInputs inputs;
			inputs.State = Worlds().StateOf(world);
			inputs.IdleLimit = Settings.IdleCloseSeconds;
			inputs.LastWorld = Worlds().Count() <= 1;

			// **Occupancy is a player standing in it, and players live in the
			// primary world.** That is the whole of what a headless server can
			// mean by "somebody is using this" - the studio's other two answers,
			// the active scene and a viewport showing it, are questions only an
			// editor can ask.
			inputs.Occupied = world == PrimaryWorld && !Players.empty();

			// **And whatever the game says is still happening.** A host can see
			// players and nothing else, so a world of NPCs on a route looks
			// abandoned from here - `scene::AwakeWorld` is the game's answer and
			// this is the only place a server can ask it. See `scene/Awake.hpp`.
			if (!inputs.Occupied) {
				engine::core::Name reason;
				bool held = false;
				Worlds().Enter(world, [&held, &reason](engine::ecs::Store &store) {
					held = engine::scene::WorldIsHeldAwake(store, &reason);
				});
				if (held) {
					inputs.Occupied = true;

					// Once, on the tick the claim starts holding it up, rather
					// than every tick - a line a second per world is a log
					// nobody reads and a claim is usually long-lived.
					if (inputs.State == engine::world::WorldState::Active && !WasHeldAwake(world)) {
						ENGINE_INFO(
							"server: '{}' is empty but held awake by '{}'",
							Worlds().NameOf(world).Text(),
							reason.Text()
						);
					}
				}
				SetHeldAwake(world, held);
			} else {
				SetHeldAwake(world, false);
			}

			// A suspended world's inbox is the one queue nothing drains, which
			// is what makes reading it reliable rather than a race with the
			// tick. Read only while suspended, for that reason.
			if (inputs.State == engine::world::WorldState::Suspended) {
				Worlds().Enter(world, [&inputs](engine::ecs::Store &store) {
					if (const auto *inbox = store.Resource<engine::world::Inbox>()) {
						inputs.InboxWaiting = !inbox->Arrived.empty();
					}
				});
			}

			// Only an active world has an idle clock and only it needs one.
			if (inputs.State == engine::world::WorldState::Active) {
				const auto found = std::find_if(Lives.begin(), Lives.end(), [world](const WorldLife &life) {
					return life.World == world;
				});

				if (found == Lives.end()) {
					// First seen. Its clock starts now rather than at zero, so a
					// world created mid-run is not immediately eligible.
					Lives.push_back(WorldLife{world, nowSeconds});
					continue;
				}
				inputs.IdleSeconds = nowSeconds - found->LastOccupied;
			}

			const engine::world::LifecycleAction action = engine::world::DecideLifecycle(inputs);

			if (action == engine::world::LifecycleAction::Resume) {
				Worlds().SetState(world, engine::world::WorldState::Active);
				TouchWorld(world, nowSeconds);
				ENGINE_INFO("server: resumed '{}' - something arrived for it", Worlds().NameOf(world).Text());
				continue;
			}

			if (action == engine::world::LifecycleAction::Leave) {
				// An occupied world's clock is restarted rather than merely not
				// read, which is what makes `IdleSeconds` mean "since the last
				// player left" on the next pass instead of "since it was made".
				if (inputs.Occupied) {
					TouchWorld(world, nowSeconds);
				}
				continue;
			}

			Worlds().SetState(world, engine::world::WorldState::Suspended);
			ENGINE_INFO(
				"server: suspended '{}' - empty for {:.4g}s",
				Worlds().NameOf(world).Text(),
				Settings.IdleCloseSeconds
			);
		}
	}

	bool Server::WasHeldAwake(engine::world::WorldId world) const {
		for (const WorldLife &life : Lives) {
			if (life.World == world) {
				return life.HeldAwake;
			}
		}
		return false;
	}

	void Server::SetHeldAwake(engine::world::WorldId world, bool held) {
		for (WorldLife &life : Lives) {
			if (life.World == world) {
				life.HeldAwake = held;
				return;
			}
		}
	}

	void Server::TouchWorld(engine::world::WorldId world, double nowSeconds) {
		for (WorldLife &life : Lives) {
			if (life.World == world) {
				life.LastOccupied = nowSeconds;
				return;
			}
		}
		Lives.push_back(WorldLife{world, nowSeconds});
	}

	void Server::ReplyToAdmission(engine::replication::ClientId client, std::vector<std::byte> bytes) {
		if (bytes.empty()) return;
		if (Replication->SendTo(client, bytes, PollNow)) {
			AdmissionReplies.erase(client.Index);
			return;
		}
		AdmissionReplies.insert_or_assign(client.Index, AdmissionReply{client, std::move(bytes)});
	}

	uint64_t Server::PacketsHeardFrom(engine::replication::ClientId client) const {
		for (const auto &link : Replication->Links())
			if (link.Client == client) return link.Link.PacketsReceived;
		return 0;
	}

	bool Server::WaitForReturning(engine::replication::ClientId client, uint64_t attempt) {
		const auto waiting = std::ranges::find(Returning, client, &ReturningPlayer::Client);
		// The second time round it is settled.
		if (waiting != Returning.end()) return PollNow < waiting->Until;
		const auto key = Replication->IdentityOf(client);
		if (!key || Players.contains(client.Index)) return false;
		const auto before = std::ranges::find_if(Players, [&](const auto &entry) {
			return Replication->IdentityOf({entry.first, entry.second.Generation}) == key;
		});
		if (before == Players.end()) return false;
		const engine::replication::ClientId held{before->first, before->second.Generation};
		const double until = PollNow + RETURNING_SECONDS;
		Returning.push_back({held, client, attempt, PacketsHeardFrom(held), until});
		// Its world waits for its player, as at any join.
		AwaitingPlayer.insert_or_assign(
			client.Index, PlayerWait{client.Generation, until + PLAYER_WAIT_SECONDS}
		);
		return true;
	}

	void Server::SettleReturning(double nowSeconds) {
		for (ReturningPlayer &returning : Returning) {
			const auto held = Players.find(returning.Before.Index);
			const bool gone = held == Players.end() || held->second.Generation != returning.Before.Generation;
			if (!gone && nowSeconds < returning.Until) continue;
			if (!gone && PacketsHeardFrom(returning.Before) <= returning.Heard + RETURNING_STRAYS) {
				ENGINE_INFO(
					"server: client {} is back as client {}", returning.Before.Index, returning.Client.Index
				);
				// Its player leaves, and a game saves it, before the new one arrives.
				Replication->Disconnect(returning.Before, nowSeconds);
			}
			returning.Until = 0.0;
			// It may have given up as well.
			if (Replication->IdentityOf(returning.Client)) AdmitFresh(returning.Client, returning.Attempt);
			AwaitingPlayer.insert_or_assign(
				returning.Client.Index, PlayerWait{returning.Client.Generation, 0.0}
			);
			returning.Client = {};
		}
		std::erase_if(Returning, [](const ReturningPlayer &returning) { return returning.Until == 0.0; });
	}

	void Server::ResumePortalSession(
		engine::replication::ClientId client, const engine::game::PortalSessionMessage &request
	) {
		using namespace engine;
		game::PortalSessionMessage response;
		response.Kind = game::PortalSessionKind::Refused;
		response.Attempt = request.Attempt;
		response.Diagnostic = "portal resume has no matching destination lease and player";
		response.World = Worlds().NameOf(PrimaryWorld).Text();
		const uint64_t peer = (uint64_t(client.Generation) << 32) | (uint64_t(client.Index) + 1);
		const auto identity = Replication->IdentityOf(client);
		if (identity && request.Claim.Destination == response.World) {
			Worlds().Enter(PrimaryWorld, [&](ecs::Store &store) {
				if (script::PortalTransferIncarnation(store) != request.Claim.DestinationIncarnation) return;
				const auto player = script::PortalTransferPlayer(store, request.Claim.Transfer);
				if (player == ecs::NULL_ENTITY || !store.Alive(player)) return;
				const auto fence = script::PortalTransferDestinationFence(store, request.Claim.Transfer);
				if (!fence) return;
				const auto assigned = Players.find(client.Index);
				if (assigned != Players.end() &&
					(assigned->second.Generation != client.Generation || assigned->second.Instance != player))
					return;
				if (request.Kind == game::PortalSessionKind::Resume) {
					if (!PortalLeases.Reserve(request.Claim, *identity, peer, player, PollNow)) return;
					response.Kind = game::PortalSessionKind::Ready;
					response.Fence = *fence;
				} else {
					if (!PortalLeases.Commit(request.Claim, peer, PollNow)) return;
					Players.insert_or_assign(client.Index, Occupant{player, client.Generation});
					response.Kind = game::PortalSessionKind::Committed;
				}
				response.Player = player;
			});
		}
		ReplyToAdmission(client, game::EncodePortalSession(response));
	}

	void Server::ProceedThroughPortal(
		engine::replication::ClientId client, const engine::game::PortalSessionMessage &request
	) {
		using namespace engine;
		const auto found = PortalDepartures.find(client.Index);
		bool accepted = false;
		if (found != PortalDepartures.end() && found->second.Client == client) {
			auto &departure = found->second;
			if (departure.Route && departure.Notified && request.Attempt == departure.Request.Attempt) {
				if (request.Kind == game::PortalSessionKind::Refused) {
					Worlds().Enter(PrimaryWorld, [&](ecs::Store &store) {
						accepted = script::CancelPortalPlayerTransfer(
							store, departure.Request.Claim.Transfer, "client refused portal transfer"
						);
					});
				} else if (request.Claim == departure.Route->Claim && PollNow < departure.Deadline &&
						   Worlds().LookupPresentation(
							   Worlds().Find(core::Name(request.Claim.Destination)), "portal-sessions"
						   ) == departure.Destination) {
					accepted = departure.Accepted;
					if (!accepted)
						Worlds().Enter(PrimaryWorld, [&](ecs::Store &store) {
							accepted = script::AdmitPortalPlayerTransfer(
								store, request.Claim.Transfer, request.Claim.DestinationIncarnation
							);
						});
					if (accepted && !departure.Accepted)
						Worlds().Enter(PrimaryWorld, [&](ecs::Store &store) {
							script::ObservePortalSession(
								store,
								ecs::NULL_ENTITY,
								script::PortalHandoffEvent::Admitted,
								departure.Request.Claim.Transfer.Sequence,
								departure.Request.Claim.Destination
							);
						});
					departure.Accepted = accepted;
				}
			}
		}
		if (accepted) return;
		game::PortalSessionMessage refusal;
		refusal.Kind = game::PortalSessionKind::Refused;
		refusal.Attempt = request.Attempt;
		refusal.Diagnostic = "source portal offer is unavailable or does not match";
		ReplyToAdmission(client, game::EncodePortalSession(refusal));
	}

	void Server::SendApproachAnswer(PortalApproach &approach, double nowSeconds) {
		if (!approach.Answer.empty() && Replication->SendTo(approach.Client, approach.Answer, nowSeconds))
			approach.Answer.clear();
	}

	void Server::PumpPortalApproaches(double nowSeconds) {
		using namespace engine;
		if (PortalSessionEndpoint.Generation == 0 || !Identity) return;

		std::vector<ApproachMouth> mouths;
		Worlds().Enter(PrimaryWorld, [&](ecs::Store &store) {
			std::vector<scene::WormholeRoute> routes;
			scene::GatherWormholeRoutes(store, routes);
			for (const auto &route : routes)
				mouths.push_back({route, store.GetFullName(route.Mouth), store.GetFullName(route.StandIn)});
		});
		const std::string source(Worlds().NameOf(PrimaryWorld).Text());
		for (const auto &[index, player] : Players) {
			const replication::ClientId client{index, player.Generation};
			core::Vector3 eye;
			if (!ViewpointOf(client, eye)) continue;
			const std::vector<ApproachCrossing> crossings = NearestApproaches(eye, source, mouths);
			std::vector<PortalApproach> &approaches = PortalApproaches[index];
			// Where the player walks from one of two mouths to one world to the
			// other, the route already answered still leads there.
			std::erase_if(approaches, [&](const PortalApproach &approach) {
				return approach.Client != client ||
					   std::ranges::none_of(crossings, [&](const ApproachCrossing &crossing) {
						   return crossing.Destination == approach.Request.Destination;
					   });
			});
			for (const ApproachCrossing &crossing : crossings) {
				if (std::ranges::any_of(approaches, [&](const PortalApproach &approach) {
						return approach.Request.Destination == crossing.Destination;
					}))
					continue;
				if (NextPortalAttempt == std::numeric_limits<uint64_t>::max()) break;
				PortalApproach approach;
				approach.Client = client;
				approach.Request.Kind = game::PortalSessionKind::Approach;
				approach.Request.Attempt = NextPortalAttempt++;
				approach.Request.World = source;
				approach.Request.Destination = crossing.Destination;
				approach.Request.Seam = crossing.Route;
				approach.Request.Through = crossing.Through;
				approach.Request.Identity = Identity->Public();
				approaches.push_back(std::move(approach));
			}
			for (PortalApproach &approach : approaches) {
				SendApproachAnswer(approach, nowSeconds);
				const auto destination = Worlds().Find(core::Name(approach.Request.Destination));
				const auto endpoint = Worlds().LookupPresentation(destination, "portal-sessions");
				if (endpoint.Generation == 0 || nowSeconds < approach.RetryAt) continue;
				if (Worlds().SendPresentation(
						PrimaryWorld,
						PortalSessionEndpoint,
						endpoint,
						approach.Request.Attempt,
						game::EncodePortalSession(approach.Request)
					) == world::PresentationStatus::Ok) {
					approach.Destination = endpoint;
					approach.RetryAt = nowSeconds + 2.0;
				}
			}
			if (approaches.empty()) PortalApproaches.erase(index);
		}
	}

	void Server::PumpPortalDepartures(double nowSeconds) {
		ENGINE_PROFILE("portal session departures");
		using namespace engine;
		if (PortalSessionEndpoint.Generation == 0) return;
		std::vector<std::pair<replication::ClientId, script::PortalTransferReceipt>> receipts;
		Worlds().Enter(PrimaryWorld, [&](ecs::Store &store) {
			const auto history = script::PortalTransferReceipts(store);
			if (world::Traced(world::PortalTrace::Transfer) && !history.empty()) {
				static std::atomic<uint32_t> emitted{0};
				if (emitted.fetch_add(1, std::memory_order_relaxed) < 8)
					ENGINE_INFO(
						"portal departure scan: tick={} players={} receipts={} pending={} "
						"first_stage={} first_subject={}",
						store.Time().Tick,
						Players.size(),
						history.size(),
						PortalDepartures.size(),
						static_cast<int>(history.front().Stage),
						history.front().Id.Sequence
					);
			}
			for (const auto &[index, player] : Players) {
				const auto pending = PortalDepartures.find(index);
				if (pending != PortalDepartures.end() &&
					pending->second.Client.Generation == player.Generation) {
					const auto receipt = std::find_if(history.begin(), history.end(), [&](const auto &entry) {
						return entry.Id == pending->second.Request.Claim.Transfer;
					});
					if (receipt != history.end()) {
						receipts.emplace_back(replication::ClientId{index, player.Generation}, *receipt);
						continue;
					}
				}
				const auto receipt = script::PortalTransferOfPlayer(store, player.Instance);
				if (receipt) receipts.emplace_back(replication::ClientId{index, player.Generation}, *receipt);
			}
		});
		for (const auto &[client, receipt] : receipts) {
			auto found = PortalDepartures.find(client.Index);
			if (found == PortalDepartures.end()) {
				// A body can turn back into the door before its client has claimed
				// it. The source seals it without that client, which is asked here
				// once it has a player.
				if (receipt.Stage != script::PortalTransferStage::Preparing &&
					receipt.Stage != script::PortalTransferStage::Prepared)
					continue;
				const auto identity = Replication->IdentityOf(client);
				const auto secret = network::SessionKey::Draw();
				if (!identity || !secret ||
					PortalDepartures.size() >= game::PortalSessionLeases::MAXIMUM_LEASES ||
					NextPortalAttempt == std::numeric_limits<uint64_t>::max()) {
					Worlds().Enter(PrimaryWorld, [&](ecs::Store &store) {
						(void)script::CancelPortalPlayerTransfer(
							store, receipt.Id, "source cannot offer player admission"
						);
					});
					continue;
				}
				PortalDeparture departure;
				departure.Client = client;
				departure.Request.Kind = game::PortalSessionKind::LeaseRequest;
				departure.Request.Attempt = NextPortalAttempt++;
				departure.Request.Claim.Transfer = receipt.Id;
				departure.Request.Claim.Destination = receipt.DestinationWorld;
				departure.Request.Claim.SourceSession = PortalSessionEndpoint.Session;
				departure.Request.Claim.Capability = secret->Tag({});
				departure.Request.Through = receipt.Through;
				departure.Request.Identity = *identity;
				departure.Deadline = nowSeconds + 20.0;
				found = PortalDepartures.emplace(client.Index, std::move(departure)).first;
			}
			auto &departure = found->second;
			if (departure.Client != client || departure.Request.Claim.Transfer != receipt.Id) continue;
			if (world::Traced(world::PortalTrace::Transfer) && receipt.Id.Sequence == 1 &&
				(receipt.Fence.H.SourceTick % 10 == 0 || !departure.Route)) {
				static std::atomic<uint32_t> emitted{0};
				if (emitted.fetch_add(1, std::memory_order_relaxed) < 16)
					ENGINE_INFO(
						"portal departure lease: attempt={} stage={} route={} notified={} accepted={} "
						"crossed={} destination_endpoint={} now={} retry={}",
						departure.Request.Attempt,
						static_cast<int>(receipt.Stage),
						departure.Route.has_value(),
						departure.Notified,
						departure.Accepted,
						departure.CrossedSent,
						Worlds()
							.LookupPresentation(
								Worlds().Find(core::Name(receipt.DestinationWorld)), "portal-sessions"
							)
							.Generation,
						nowSeconds,
						departure.RetryAt
					);
			}
			if (receipt.Stage == script::PortalTransferStage::Refused) {
				game::PortalSessionMessage terminal;
				terminal.Attempt = departure.Request.Attempt;
				terminal.Kind = game::PortalSessionKind::Refused;
				terminal.Diagnostic =
					receipt.Diagnostic.empty() ? "portal transfer refused" : receipt.Diagnostic;
				if (Replication->SendTo(client, game::EncodePortalSession(terminal), nowSeconds))
					PortalDepartures.erase(found);
				continue;
			}
			if (receipt.Stage == script::PortalTransferStage::Committed && departure.Route &&
				!departure.CrossedSent) {
				game::PortalSessionMessage crossed;
				crossed.Attempt = departure.Request.Attempt;
				crossed.Kind = game::PortalSessionKind::Crossed;
				crossed.Claim = departure.Route->Claim;
				crossed.Fence = receipt.Fence;
				departure.CrossedSent =
					Replication->SendTo(client, game::EncodePortalSession(crossed), nowSeconds);
				if (departure.CrossedSent)
					Worlds().Enter(PrimaryWorld, [&](ecs::Store &store) {
						script::ObservePortalSession(
							store,
							ecs::NULL_ENTITY,
							script::PortalHandoffEvent::CrossedNotified,
							departure.Request.Claim.Transfer.Sequence,
							departure.Request.Claim.Destination
						);
					});
				// Adoption can wait after physical commit. Renew until the destination
				// confirms adoption; the source connection may remain for presentation.
			}
			if (departure.CrossedSent && departure.Route && receipt.Motion &&
				receipt.Motion->DestinationIncarnation == departure.Route->Claim.DestinationIncarnation &&
				receipt.Motion->DestinationTick > departure.MotionSentTick) {
				game::PortalSessionMessage motion;
				motion.Kind = game::PortalSessionKind::Motion;
				motion.Attempt = departure.Request.Attempt;
				motion.Claim = departure.Route->Claim;
				motion.Motion = receipt.Motion;
				if (Replication->SendTo(client, game::EncodePortalSession(motion), nowSeconds))
					departure.MotionSentTick = receipt.Motion->DestinationTick;
			}
			if (receipt.Stage == script::PortalTransferStage::Cancelling) continue;
			if (!departure.Accepted && nowSeconds >= departure.Deadline) {
				Worlds().Enter(PrimaryWorld, [&](ecs::Store &store) {
					(void)script::CancelPortalPlayerTransfer(
						store, receipt.Id, "portal lease or client readiness expired"
					);
				});
				continue;
			}
			const auto destination = Worlds().Find(core::Name(receipt.DestinationWorld));
			const auto endpoint = Worlds().LookupPresentation(destination, "portal-sessions");
			if (departure.Destination.Generation != 0 && endpoint != departure.Destination) {
				Worlds().Enter(PrimaryWorld, [&](ecs::Store &store) {
					(void)script::CancelPortalPlayerTransfer(
						store, receipt.Id, "portal destination endpoint changed"
					);
				});
				continue;
			}
			if (endpoint.Generation != 0 && nowSeconds >= departure.RetryAt) {
				auto request = departure.Request;
				if (departure.Route)
					request.Claim.DestinationIncarnation = departure.Route->Claim.DestinationIncarnation;
				if (Worlds().SendPresentation(
						PrimaryWorld,
						PortalSessionEndpoint,
						endpoint,
						request.Attempt,
						game::EncodePortalSession(request)
					) == world::PresentationStatus::Ok) {
					departure.Destination = endpoint;
					departure.RetryAt =
						nowSeconds + (departure.Route ? Settings.PortalLeaseRenewSeconds : .25);
				}
			}
			if (departure.Route && !departure.Notified) {
				auto transfer = *departure.Route;
				transfer.Kind = game::PortalSessionKind::Transfer;
				transfer.Through = departure.Request.Through;
				transfer.Address = ForwardedAddress(transfer.Address);
				departure.Notified =
					Replication->SendTo(client, game::EncodePortalSession(transfer), nowSeconds);
				if (departure.Notified)
					Worlds().Enter(PrimaryWorld, [&](ecs::Store &store) {
						script::ObservePortalSession(
							store,
							ecs::NULL_ENTITY,
							script::PortalHandoffEvent::ClientNotified,
							departure.Request.Claim.Transfer.Sequence,
							departure.Request.Claim.Destination
						);
					});
			}
		}
		for (auto &[_, departure] : PortalDepartures) {
			// The committed player has left Players, but the departure must keep
			// renewing until its destination confirms adoption. Otherwise one lost
			// final reply leaves the source lease alive forever.
			if (!departure.Route || !departure.CrossedSent || nowSeconds < departure.RetryAt) continue;
			const auto destination = Worlds().Find(core::Name(departure.Request.Claim.Destination));
			const auto endpoint = Worlds().LookupPresentation(destination, "portal-sessions");
			if (endpoint.Generation == 0 || endpoint != departure.Destination) continue;
			auto request = departure.Request;
			request.Claim.DestinationIncarnation = departure.Route->Claim.DestinationIncarnation;
			if (Worlds().SendPresentation(
					PrimaryWorld,
					PortalSessionEndpoint,
					endpoint,
					request.Attempt,
					game::EncodePortalSession(request)
				) == world::PresentationStatus::Ok)
				departure.RetryAt = nowSeconds + Settings.PortalLeaseRenewSeconds;
		}
	}

	void Server::PumpTeleportHandoffs(double nowSeconds) {
		using namespace engine;
		if (Replication == nullptr || !Identity || Socket == nullptr) return;
		// **How long each side waits.** The source gives a running destination
		// ten seconds to answer. The destination holds an arrival for thirty,
		// which covers the answer, the source's forward and a fresh connection
		// with its handshake. The source waits that long for its client to go.
		constexpr double DEPARTURE_SECONDS = 10.0;
		// A reserved server may first have to start and load the place.
		constexpr double RESERVED_DEPARTURE_SECONDS = 60.0;
		constexpr double WAITING_NOTICE_SECONDS = 1.0;
		constexpr double RESERVATION_SECONDS = 30.0;
		// Past the destination's hold, so a client that claimed there is always
		// heard of before the source decides it stayed.
		constexpr double LEAVING_SECONDS = RESERVATION_SECONDS + 2.0;
		constexpr double ANSWER_SECONDS = 10.0;

		std::vector<std::string> places;
		for (const auto world : Worlds().Worlds())
			if (Worlds().IsRemote(world) &&
				script::SplitInstanceName(Worlds().NameOf(world).Text()).PrivateServer.empty())
				places.emplace_back(Worlds().NameOf(world).Text());

		std::vector<std::pair<ecs::Entity, std::vector<std::byte>>> notices;
		std::vector<replication::ClientId> departed;
		Worlds().Enter(PrimaryWorld, [&](ecs::Store &store) {
			// The world's own system opens the answer channel and collects from it.
			if (store.Resource<script::TeleportHandoffs>() == nullptr)
				store.SetResource(script::TeleportHandoffs{});
			auto &handoffs = *store.ResourceMutable<script::TeleportHandoffs>();
			handoffs.Places = std::move(places);
			if (Settings.ReservedServers > 0) handoffs.Reservable = ProjectPlaces;
			handoffs.Clients.clear();
			for (const auto &[index, occupant] : Players) {
				const auto key = Replication->IdentityOf({index, occupant.Generation});
				if (key) handoffs.Clients[occupant.Instance.Id] = key->ToHex();
			}
			// An arrival nobody has claimed may be sent on already, and its token
			// is for the same client.
			handoffs.Unclaimed.clear();
			for (const auto &[token, reservation] : TeleportReservations) {
				if (reservation.Client.empty()) continue;
				handoffs.Clients[reservation.Player.Id] = reservation.Client;
				handoffs.Unclaimed[reservation.Client] = reservation.Player;
			}
			const auto departures = std::exchange(handoffs.Departures, {});
			const auto arrivals = std::exchange(handoffs.Arrivals, {});
			const auto answers = std::exchange(handoffs.Answers, {});

			// Each arrival is answered with where its client should come.
			const std::string here(script::SplitInstanceName(store.Name()).Place);
			for (const auto &arrival : arrivals) {
				game::TeleportHandoff answer;
				answer.Place = here;
				answer.Token = arrival.Token;
				if (arrival.Refusal.empty()) {
					answer.Port = Socket->Local().Port;
					answer.Address = PublicAddress;
					answer.Identity = Identity->Public();
				} else {
					answer.Refusal = arrival.Refusal;
					answer.Outcome = arrival.Outcome;
				}
				TeleportAnswers.push_back(
					{arrival.From, game::EncodeTeleportHandoff(answer), nowSeconds + ANSWER_SECONDS}
				);
				if (!arrival.Refusal.empty()) {
					ENGINE_WARN(
						"server: refused a teleport from '{}': {}", arrival.From.Text(), arrival.Refusal
					);
					continue;
				}
				TeleportReservations[arrival.Token] = {
					arrival.Player, arrival.Client, arrival.From, nowSeconds + RESERVATION_SECONDS
				};
			}

			// Scripts share the world's message budget, so a large party's answers
			// may take more than one tick.
			world::Postbox box(store);
			while (!TeleportAnswers.empty()) {
				const TeleportAnswer &next = TeleportAnswers.front();
				if (nowSeconds < next.Deadline &&
					box.SendTo(next.To.Text(), script::TELEPORT_HANDOFF_CHANNEL, next.Payload).Value ==
						world::Ticket::NONE)
					break;
				if (nowSeconds >= next.Deadline)
					ENGINE_WARN("server: could not answer a teleport from '{}'", next.To.Text());
				TeleportAnswers.pop_front();
			}

			// An arrival nobody claimed is a body nobody will drive.
			std::erase_if(TeleportReservations, [&](const auto &entry) {
				const ecs::Entity player = entry.second.Player;
				// The same client came again, or a script removed it.
				if (!store.Alive(player)) return true;
				if (nowSeconds < entry.second.Deadline) return false;
				(void)scene::RemoveCharacter(store, player);
				store.DestroyInstance(player);
				ENGINE_WARN("server: a teleported player was never claimed and was removed");
				return true;
			});

			// **The player stays.** It is still this client's until the client
			// disconnects, which is when `PlayerRemoving` fires.
			for (const auto &departure : departures) {
				// A script that tries again after a failure replaces the old wait,
				// whose late answer must not end the new flight.
				std::erase_if(TeleportDepartures, [&](const auto &entry) {
					return entry.second.Player == departure.Player;
				});
				TeleportDepartures[departure.Token] = {
					.Player = departure.Player,
					.Place = departure.Place,
					.Answer = std::nullopt,
					.WaitingAt = nowSeconds + WAITING_NOTICE_SECONDS,
					.Deadline =
						nowSeconds + (script::SplitInstanceName(departure.Instance).PrivateServer.empty()
										  ? DEPARTURE_SECONDS
										  : RESERVED_DEPARTURE_SECONDS),
				};
				ENGINE_INFO("server: player leaving for '{}', waiting for it to answer", departure.Instance);
			}

			for (const auto &bytes : answers) {
				game::TeleportClaim claimed;
				if (game::DecodeTeleportClaim(bytes, claimed)) {
					// The client is in the destination. One that kept this
					// connection as well must not go on playing in both.
					const auto left = TeleportDepartures.find(claimed.Token);
					if (left != TeleportDepartures.end() && left->second.Client)
						departed.push_back(*left->second.Client);
					continue;
				}
				game::TeleportHandoff answer;
				if (!game::DecodeTeleportHandoff(bytes, answer)) continue;
				const auto found = TeleportDepartures.find(answer.Token);
				if (found == TeleportDepartures.end() || found->second.Client || found->second.Answer)
					continue;
				TeleportDepartureWait &waiting = found->second;
				if (!answer.Refusal.empty()) {
					ENGINE_WARN("server: '{}' refused a teleport: {}", waiting.Place, answer.Refusal);
					(void)script::FailTeleport(store, waiting.Player, answer.Outcome, answer.Refusal);
					TeleportDepartures.erase(found);
					continue;
				}
				answer.Place = waiting.Place;
				answer.Address = ForwardedAddress(answer.Address);
				waiting.Answer = std::move(answer);
				waiting.Deadline = nowSeconds + DEPARTURE_SECONDS;
			}

			// The client is told only now, with the destination already holding its
			// player: which server, at which address and port, and the key that
			// server must prove. A player a script sent on before its client had
			// claimed it waits here for that client.
			for (auto &[token, waiting] : TeleportDepartures) {
				if (!waiting.Answer) continue;
				const auto occupant = std::ranges::find_if(Players, [&](const auto &entry) {
					return entry.second.Instance == waiting.Player;
				});
				if (occupant == Players.end()) continue;
				const replication::ClientId client{occupant->first, occupant->second.Generation};
				const game::TeleportHandoff answer = *std::exchange(waiting.Answer, std::nullopt);
				// Behind the events already on their way, which go with the
				// connection the client drops on this.
				if (!Replication->SendAfterWorld(client, game::EncodeTeleportHandoff(answer), nowSeconds)) {
					(void)script::FailTeleport(
						store, waiting.Player, script::TeleportOutcome::Failure, "the client is not reachable"
					);
					continue;
				}
				ENGINE_INFO("server: handed a client to '{}' on port {}", answer.Place, answer.Port);
				waiting.Client = client;
				waiting.Deadline = nowSeconds + LEAVING_SECONDS;
				script::AdvanceTeleport(store, waiting.Player, script::TeleportState::InProgress);
			}

			std::erase_if(TeleportDepartures, [&](auto &entry) {
				TeleportDepartureWait &waiting = entry.second;
				// Gone with its client, or failed by the router before anybody
				// answered.
				if (!script::IsTeleporting(store, waiting.Player)) return true;
				if (!waiting.Client && waiting.WaitingAt != 0 && nowSeconds >= waiting.WaitingAt) {
					waiting.WaitingAt = 0;
					script::AdvanceTeleport(store, waiting.Player, script::TeleportState::WaitingForServer);
				}
				if (nowSeconds < waiting.Deadline) return false;
				const char *why = waiting.Client   ? "the client did not leave"
								  : waiting.Answer ? "the player has no client"
												   : "the destination did not answer";
				ENGINE_WARN("server: teleport to '{}' failed: {}; the player stays here", waiting.Place, why);
				(void)script::FailTeleport(store, waiting.Player, script::TeleportOutcome::Failure, why);
				return true;
			});

			notices = game::TeleportNoticeMessages(store, TeleportNoticeCursor);
		});

		for (const auto &[player, bytes] : notices)
			for (const auto &[index, occupant] : Players)
				if (occupant.Instance == player)
					(void)Replication->SendTo({index, occupant.Generation}, bytes, nowSeconds);

		// Last, because dropping a client takes its player out of the world.
		for (const replication::ClientId client : departed) {
			ENGINE_WARN("server: dropping a client that is already in the place it was sent to");
			Replication->Disconnect(client, nowSeconds);
		}
	}

	void
	Server::ClaimTeleport(engine::replication::ClientId client, const engine::game::TeleportClaim &claim) {
		using namespace engine;
		game::PortalSessionMessage response;
		response.Kind = game::PortalSessionKind::Refused;
		response.Attempt = 1;
		response.World = Worlds().NameOf(PrimaryWorld).Text();
		response.Diagnostic = "teleport claim is not held here";

		const auto reserved = TeleportReservations.find(claim.Token);
		const auto key = Replication->IdentityOf(client);
		const bool keyMatches =
			reserved != TeleportReservations.end() &&
			(reserved->second.Client.empty() || (key && key->ToHex() == reserved->second.Client));
		if (reserved == TeleportReservations.end() || !keyMatches || Players.contains(client.Index)) {
			const char *why = reserved == TeleportReservations.end() ? "no arrival holds its token"
							  : !keyMatches							 ? "the arrival is for another key"
																	 : "it already has a player";
			ENGINE_WARN_EVERY(1.0, "server: refused a teleport claim from client {}: {}", client.Index, why);
			ReplyToAdmission(client, game::EncodePortalSession(response));
			return;
		}

		const ecs::Entity player = reserved->second.Player;
		// The source drops this client if it is still there.
		TeleportAnswers.push_back({reserved->second.From, game::EncodeTeleportClaim(claim), PollNow + 10.0});
		TeleportReservations.erase(reserved);
		Worlds().Enter(PrimaryWorld, [&](ecs::Store &store) {
			if (!store.Alive(player)) return;
			Players[client.Index] = Occupant{player, client.Generation};
			CellInterest::Welcome(store, player);
			// The arrival was rebuilt without a client; its interface copy is made
			// now, exactly as a fresh join makes one.
			(void)script::ResetPlayerGui(store, player);
			response.Kind = game::PortalSessionKind::Ready;
			response.Player = player;
			response.Diagnostic.clear();
			ENGINE_INFO("server: a teleported player was claimed by its client");
		});
		ReplyToAdmission(client, game::EncodePortalSession(response));
	}

	void Server::PumpPortalSessions(double nowSeconds) {
		using namespace engine;
		PortalLeases.Expire(nowSeconds);
		PumpPortalDepartures(nowSeconds);
		for (const auto &message : Worlds().TakePresentation(PortalSessionEndpoint)) {
			game::PortalSessionMessage request;
			if (message.To != PortalSessionEndpoint || message.From.Channel != "portal-sessions" ||
				!game::DecodePortalSession(message.Payload, request) ||
				request.Attempt != message.Correlation)
				continue;
			if (request.Kind == game::PortalSessionKind::LeaseRoute ||
				request.Kind == game::PortalSessionKind::LeaseAdopted ||
				request.Kind == game::PortalSessionKind::Refused) {
				for (auto &[index, departure] : PortalDepartures) {
					if (departure.Request.Attempt != request.Attempt || departure.Destination != message.From)
						continue;
					if (request.Kind == game::PortalSessionKind::Refused) {
						Worlds().Enter(PrimaryWorld, [&](ecs::Store &store) {
							(void)script::CancelPortalPlayerTransfer(
								store, departure.Request.Claim.Transfer, "destination refused portal lease"
							);
						});
						break;
					}
					auto claim = request.Claim;
					claim.DestinationIncarnation = 0;
					if (claim != departure.Request.Claim ||
						(departure.Route && departure.Route->Claim != request.Claim))
						break;
					if (request.Kind == game::PortalSessionKind::LeaseAdopted) {
						if (test_support::PortalAcknowledgementLoss.Consume()) break;
						if (departure.Route && departure.CrossedSent) PortalDepartures.erase(index);
						break;
					}
					if (!departure.Route)
						Worlds().Enter(PrimaryWorld, [&](ecs::Store &store) {
							script::ObservePortalSession(
								store,
								ecs::NULL_ENTITY,
								script::PortalHandoffEvent::Routed,
								departure.Request.Claim.Transfer.Sequence,
								departure.Request.Claim.Destination
							);
						});
					departure.Route = request;
					break;
				}
				continue;
			}
			if (request.Kind == game::PortalSessionKind::Approach) {
				for (auto &[index, approaches] : PortalApproaches) {
					const auto asked = std::ranges::find_if(approaches, [&](const PortalApproach &approach) {
						return approach.Request.Attempt == request.Attempt &&
							   approach.Destination == message.From &&
							   request.World == approach.Request.World &&
							   request.Destination == approach.Request.Destination &&
							   request.Seam == approach.Request.Seam && request.Port != 0;
					});
					if (asked == approaches.end()) continue;
					auto forward = request;
					forward.Address = ForwardedAddress(request.Address);
					asked->Answer = game::EncodePortalSession(forward);
					SendApproachAnswer(*asked, nowSeconds);
					break;
				}
				if (request.Port != 0) continue;
				if (request.World != message.From.World || request.Destination != PortalSessionEndpoint.World)
					continue;
				game::PortalSessionMessage response = request;
				response.Port = ListeningOn().Port;
				if (!Identity || response.Port == 0) continue;
				// One already looking in asks again too, and keeps its answer: its
				// route only has to outlive a full house.
				const size_t viewers = Replication->Count() - std::min(Replication->Count(), Players.size());
				if (viewers >= Settings.MaximumViewers) continue;
				response.Address = PublicAddress;
				response.Identity = Identity->Public();
				(void)Worlds().SendPresentation(
					PrimaryWorld,
					PortalSessionEndpoint,
					message.From,
					message.Correlation,
					game::EncodePortalSession(response)
				);
				continue;
			}
			if (request.Kind != game::PortalSessionKind::LeaseRequest ||
				request.Claim.Transfer.SourceWorld != message.From.World ||
				request.Claim.SourceSession != message.From.Session ||
				request.Claim.Destination != PortalSessionEndpoint.World)
				continue;
			if (test_support::PortalProducerRestart.ArmedWith(Worlds().NameOf(PrimaryWorld).Id()) &&
				ImageProcess.Started() && ImageProcess.Kill())
				(void)test_support::PortalProducerRestart.Consume();
			game::PortalSessionMessage response;
			response.Kind = game::PortalSessionKind::Refused;
			response.Attempt = request.Attempt;
			response.Diagnostic = "destination player transfer is unavailable";
			const bool full = Players.size() >= Settings.MaximumClients &&
							  !PortalLeases.Adopted(request.Claim, request.Identity, nowSeconds);
			if (full) response.Diagnostic = "destination is full";
			if (Identity && !full) {
				uint64_t incarnation = 0;
				Worlds().Enter(PrimaryWorld, [&](ecs::Store &store) {
					incarnation = script::PortalTransferIncarnation(store);
				});
				if (incarnation != 0 && (request.Claim.DestinationIncarnation == 0 ||
										 request.Claim.DestinationIncarnation == incarnation)) {
					request.Claim.DestinationIncarnation = incarnation;
					if (PortalLeases.Offer(request.Claim, request.Identity, nowSeconds)) {
						response = request;
						// Renew the retry window before replying, so a lost adoption reply
						// can be recovered by the source's next lease request.
						response.Kind = PortalLeases.Adopted(request.Claim, request.Identity, nowSeconds)
											? game::PortalSessionKind::LeaseAdopted
											: game::PortalSessionKind::LeaseRoute;
						response.Identity = Identity->Public();
						response.Port = ListeningOn().Port;
						response.Address = PublicAddress;
					}
				}
			}
			(void)Worlds().SendPresentation(
				PrimaryWorld,
				PortalSessionEndpoint,
				message.From,
				message.Correlation,
				game::EncodePortalSession(response)
			);
		}
	}

	void Server::ServeClients(double nowSeconds) {
		ENGINE_PROFILE_CAT("Server::ServeClients", engine::core::ProfileCategory::Network);

		ServeDiscovery(nowSeconds);

		if (Replication == nullptr) {
			return;
		}

		// Callbacks inside the poll stamp replies with this tick's clock.
		PollNow = nowSeconds;
		PumpPortalSessions(nowSeconds);
		PumpTeleportHandoffs(nowSeconds);
		PumpShardClients(nowSeconds);
		RetireWhenEmpty(nowSeconds);

		// Inbound first, so an acknowledgement that arrived this tick is counted
		// before this tick's delta is built against it.
		Replication->Poll(nowSeconds);
		SettleReturning(nowSeconds);

		// Retain refused bytes without requiring the client to repeat an already
		// delivered request. Ahead of the publish, so a client knows its player
		// before the world that holds it.
		const auto sendReplies = [this, nowSeconds] {
			std::erase_if(AdmissionReplies, [this, nowSeconds](const auto &entry) {
				const auto &reply = entry.second;
				return Replication->SendTo(reply.Client, reply.Bytes, nowSeconds);
			});
		};
		sendReplies();

		// **Where everybody is, before the delta is built against it.** The
		// score sorts a client's world by distance from its viewpoint, so a
		// viewpoint refreshed *after* the publish would order every tick by
		// where that client stood on the previous one - invisible while a
		// player stands still and exactly wrong while they run.
		UpdateClientViewpoints();
		PumpPortalApproaches(nowSeconds);
		AnswerViewers(nowSeconds);

		// **Asked once per frame, and asking is what clears it.** A world with
		// no replication rate answers `true` after every tick, which is what
		// this program did before rates existed. A world at 20 Hz inside a 60 Hz
		// simulation answers `true` on one tick in three, and the world has been
		// holding its change bits across the other two so that the delta built
		// below covers all three - see `World::Tick`.
		const bool publishDue = Worlds().TakeReplicationTick(PrimaryWorld);
		const auto actualState = Worlds().StateOf(PrimaryWorld);
		const bool weatherSuspended = actualState == engine::world::WorldState::Suspended ||
									  actualState == engine::world::WorldState::Faulted;

		Worlds().Enter(
			PrimaryWorld, [this, nowSeconds, publishDue, weatherSuspended](engine::ecs::Store &store) {
				// A failed physics tick can leave integrated rows that must never reach a replica.
				if (const auto *work = engine::physics::PhysicsWorkBudgetOf(store); work && work->Blocked) {
					Replication->Flush(nowSeconds);
					return;
				}
				{
					ENGINE_PROFILE_CAT("Server::NetworkLatency", engine::core::ProfileCategory::Network);
					const double global = Worlds().SettingsOf(PrimaryWorld).GlobalSimulatedNetworkLatency;
					for (const auto &[slot, occupant] : Players) {
						if (!store.Alive(occupant.Instance)) {
							continue;
						}
						const auto *network =
							store.Get<engine::scene::PlayerNetworkComponent>(occupant.Instance);
						const double local = network != nullptr ? network->LocalSimulatedNetworkLatency : 0.0;
						Replication->SetSimulatedLatency(
							engine::replication::ClientId{slot, occupant.Generation}, global + local
						);
					}
				}

				// **What the clients that own something said, applied before this
				// tick is published.** Applying after would publish a delta built
				// from last tick's value and send the owner's own state back to it
				// one tick stale, which is a client fighting its own echo.
				//
				// Who may write is `Authority::SetOwnership`'s business - see the
				// predicate in `BeginListening` - and what they may say is
				// `OwnedState`'s, which puts an implausible assembly back where the
				// server had it. A world where nothing has been handed over sees
				// empty loops.
				(void)OwnedState.Begin(store);
				Replication->ApplyOwnedState(store);
				if (const auto judged = OwnedState.Check(store); judged.Revoked != 0)
					ENGINE_WARN(
						"server: took {} owned assemblies back after too many corrections", judged.Revoked
					);

				// Before `ClearChanges`, which the world does at the start of its
				// next tick - the bits are the delta source and reading them after
				// they are cleared is how a tick's worth of movement goes missing.
				//
				// The borrow is opened and closed around exactly this call, so the
				// priority callbacks read the store this walk is in rather than
				// entering the world again per candidate. See `Publishing`.
				//
				// **The visibility survey immediately before it, inside the same
				// entry**, because what it works out is only true of the world as it
				// stands now - and nothing between the two mutates one.
				//
				// **The survey and the publish are skipped together on a tick this
				// world does not publish.** What the survey works out is only true
				// of the world as it stands, so running it for a delta nobody is
				// building is its whole cost for nothing.
				// Automatic scheduler faults bypass requested-state observers. Refresh within the owner
				// entry.
				(void)engine::weather::SetWeatherWorldPaused(store, weatherSuspended);
				(void)engine::weather::PrepareWeatherClockPublication(store, nowSeconds);
				const auto *clockPublication = store.Resource<engine::scene::WeatherClockPublication>();
				const bool clockPublicationDue = clockPublication && clockPublication->Pending;
				if (!publishDue && !clockPublicationDue && !Replication->Authority().HasPendingSnapshots()) {
					// **The wire is still pumped.** `Listener::Flush` exists for
					// exactly this caller: acknowledgements that never leave fill
					// the far side's reliable window, and a link that is working
					// perfectly then gives up. What waits for the next published
					// tick is the queued outgoing messages, which is what a
					// replication rate is asking for.
					Replication->Flush(nowSeconds);
					return;
				}

				if (clockPublicationDue) {
					const auto publicationGeneration = clockPublication->Generation;
					SurveyVisibility(store);
					// Suspension may occur on an already acknowledged simulation tick.
					// The reliable lane carries its final anchor independently of tick acks.
					bool accepted = true;
					for (const auto &[provider, clock] : engine::weather::WeatherClockSamples(store)) {
						if (!engine::scene::VisibleToClients(store, provider)) continue;
						engine::core::ByteWriter message;
						engine::scene::WriteWeatherClockUpdate(message, provider, clock);
						accepted &= Replication->BroadcastEntityState(
							store, provider, message.Bytes(), nowSeconds, publicationGeneration
						);
					}
					if (accepted) {
						auto publication = *store.Resource<engine::scene::WeatherClockPublication>();
						publication.Pending = false;
						store.SetResource(publication);
					}
				}

				SurveyVisibility(store);
				PublishFirst.Class = engine::ecs::Classes::Find(engine::core::Name("ReplicatedFirst"));
				PublishFirst.Service = engine::scene::ServiceOf(store, PublishFirst.Class);
				PublishFirst.Holds = PublishFirst.Service != engine::ecs::NULL_ENTITY &&
									 store.HasChildren(PublishFirst.Service);
				SurveyCells(store);
				SurveyTerrainEdits(store);
				SurveyViewers(store, nowSeconds);
				Publishing = &store;
				Replication->Publish(store, store.Time().Tick, nowSeconds);
				Publishing = nullptr;
				// The tick is complete and ApplyInputs below has not advanced the input
				// frontier yet. Scheduled portal input supplies its physics-applied prefix;
				// ordinary input uses the consumed prefix from the completed step.
				for (auto &[index, occupant] : Players) {
					if (occupant.MotionSentTick >= store.Time().Tick) continue;
					const engine::replication::ClientId client{index, occupant.Generation};
					const auto status = Replication->Authority().StatusOf(client);
					const auto sample =
						engine::game::CapturePlayerMotion(store, occupant.Instance, status.ConsumedInput);
					if (!sample) continue;
					const auto bytes = engine::game::EncodePlayerMotion(*sample);
					if (!Replication->SendTo(client, bytes, nowSeconds)) continue;
					occupant.MotionSentTick = store.Time().Tick;
					engine::core::Metrics::Count("server.player.motion.bytes", bytes.size());
				}
				// RemoteEvent pushes, after this tick's delta and heard only after
				// the client has it: an event never outruns the instances it names.
				for (const auto &[index, occupant] : Players) {
					const engine::replication::ClientId client{index, occupant.Generation};
					engine::script::DeliverRemoteEvents(
						store,
						occupant.Instance,
						[this, client, nowSeconds](std::span<const std::byte> message) {
							return Replication->SendAfterWorld(client, message, nowSeconds);
						}
					);
				}
				// Chat for each connected player, by the same rule. A link with no
				// room keeps the rest for the next tick, in order.
				engine::script::ReachTextChat(store).Fanout = true;
				for (const auto &[index, occupant] : Players) {
					const engine::replication::ClientId client{index, occupant.Generation};
					engine::script::DeliverTextChat(
						store,
						occupant.Instance,
						[this, client, nowSeconds](const engine::script::TextChatMessage &message) {
							const std::vector<std::byte> bytes = engine::game::EncodeTextChatMessage(message);
							return bytes.empty() || Replication->SendAfterWorld(client, bytes, nowSeconds);
						}
					);
				}
			}
		);

		// **After the world, and that ordering is the whole of "content must not
		// starve the simulation".** `Publish` has already spent what this tick's
		// delta needed out of each link's budget, so what a relayed chunk is
		// offered is whatever is left - and `SendTo` refusing is ordinary
		// backpressure, so the piece goes out on the next tick from where it
		// stopped rather than being lost.
		if (ContentLink != nullptr) {
			ENGINE_PROFILE_CAT("Server::ContentRelay", engine::core::ProfileCategory::Network);
			ContentLink->Pump([this](
								  engine::replication::ClientId client, std::span<const std::byte> payload
							  ) { return Replication->SendTo(client, payload, PollNow); });
		}

		{
			ENGINE_PROFILE_CAT("Server::ApplyInputs", engine::core::ProfileCategory::Simulation);
			ApplyInputs();
		}
		// A body frozen for a portal transfer applies none of the input it forwards,
		// so that input is not consumed here. The client keeps predicting it, and
		// what it shows is what the destination catches up to after commit.
		Worlds().Enter(PrimaryWorld, [&](engine::ecs::Store &store) {
			for (const auto &[index, occupant] : Players)
				if (const auto frozen = engine::script::FrozenPortalPlayerInput(store, occupant.Instance))
					Replication->Authority().HoldConsumedInput({index, occupant.Generation}, *frozen);
		});
		Replication->ClearInputs();

		Replication->Advance(nowSeconds);
		// Only for a server somebody can ask: a sample reads every client.
		if (Settings.ControlPort >= 0 && LinkRecord.Due(nowSeconds)) {
			uint64_t tick = 0;
			Worlds().Enter(PrimaryWorld, [&tick](engine::ecs::Store &store) { tick = store.Time().Tick; });
			engine::replication::LinkSample sample =
				engine::replication::SampleOf(*Replication, tick, nowSeconds);
			if (const auto *conditions = engine::net::ConditionsOf(Socket.get())) {
				sample.Arriving = conditions->Stats();
				sample.Leaving = conditions->OutboundStats();
			}
			LinkRecord.Add(sample);
		}
		// Advance frees the next send allowance.
		sendReplies();
	}

	void Server::SampleDashboard() {
		engine::dashboard::HostSample sample;
		sample.Worlds = engine::dashboard::ReadWorlds(Worlds(), Web.Wanted().WorldDetails);
		if (Replication)
			for (const auto &one : Replication->Links())
				sample.Links.push_back(
					engine::dashboard::ReadLink("client " + std::to_string(one.Client.Index), one.Link)
				);
		Web.Give(std::move(sample));
	}

	bool Server::ConfigureWorldPlacement() {
		if (Settings.Worlds == 0) {
			ENGINE_ERROR("--worlds must be at least one");
			return false;
		}
		if (IsHost() || Settings.Worlds == 1) {
			return true;
		}
		if (Settings.Listening) {
			ENGINE_ERROR(
				"--worlds above one is a headless simulation mode and cannot be combined with --listen"
			);
			return false;
		}
		if (!Settings.RemoteWorlds.empty()) {
			ENGINE_ERROR("--worlds and --remote-world cannot describe placement at the same time");
			return false;
		}

		const engine::game::ProjectKind kind = engine::game::ClassifyProject(Settings.GamePath);
		if (kind == engine::game::ProjectKind::WorldFile || kind == engine::game::ProjectKind::GameFile ||
			kind == engine::game::ProjectKind::UniverseFolder ||
			kind == engine::game::ProjectKind::ProjectZip) {
			ENGINE_ERROR("--worlds duplicates a scripted scene, not a multi-world project");
			return false;
		}

		const unsigned physicalCores = engine::parallel::PhysicalCoreCount();
		if (physicalCores == 0) {
			ENGINE_WARN(
				"physical-core placement is unavailable on this platform; {} worlds will stay in one process",
				Settings.Worlds
			);
			Settings.Processes = 1;
			LocalWorlds = Settings.Worlds;
			return true;
		}

		const uint32_t requested = Settings.Processes;
		const WorldProcessPlan placement =
			PlanWorldProcesses(Settings.Worlds, physicalCores, Settings.Processes);
		Settings.Processes = placement.Processes;
		const uint32_t wanted = requested == 0 ? physicalCores : requested;
		if (Settings.Processes != wanted) {
			ENGINE_WARN(
				"{} process(es) requested for {} world(s) on {} physical core(s); using {}",
				wanted,
				Settings.Worlds,
				physicalCores,
				Settings.Processes
			);
		}

		AutomaticWorldPlacement = placement.RemoteHosts > 0;
		RemoteHosts = placement.RemoteHosts;
		LocalWorlds = placement.LocalWorlds;

		Settings.RemoteWorlds.reserve(Settings.Worlds - LocalWorlds);
		for (uint32_t index = LocalWorlds; index < Settings.Worlds; index++) {
			Settings.RemoteWorlds.push_back(WorldName(index));
		}
		return true;
	}

	size_t Server::PlannedHosts() const {
		// Hosts that join run on machines of their own.
		if (Settings.RemoteWorlds.empty() || Settings.AcceptHostsPort >= 0) {
			return 0;
		}

		// The same planner the driver uses, run early for its count alone. Two
		// different answers to "how many hosts" is how a worker budget stops
		// matching the processes it was budgeted for.
		std::vector<engine::world::WorldSettings> remote;
		remote.reserve(Settings.RemoteWorlds.size());
		for (const std::string &name : Settings.RemoteWorlds) {
			engine::world::WorldSettings world;
			world.Name = engine::core::Name(name);
			remote.push_back(world);
		}

		if (RemoteHosts > 0) {
			return engine::world::PlanHostsAcross(remote, RemoteHosts).size();
		}
		return engine::world::PlanHosts(remote, Settings.Listening ? 1u : Settings.WorldsPerHost).size();
	}

	engine::world::WorldSettings Server::HostedWorldSettings(engine::core::Name name) const {
		engine::world::WorldSettings world;
		world.Name = name;
		world.TickRate = Settings.TickRate;
		world.PhysicsTickRate = Settings.PhysicsTickRate;
		world.ReplicationTickRate = Settings.ReplicationTickRate;
		return world;
	}

	size_t Server::RunningReservedServers() const {
		return Driver_ == nullptr || IsHost() ? 0 : Driver_->OnDemandHosts();
	}

	void Server::RetireWhenEmpty(double nowSeconds) {
		if (Link == nullptr ||
			engine::script::SplitInstanceName(Worlds().NameOf(PrimaryWorld).Text()).PrivateServer.empty())
			return;
		if (!Players.empty() || !TeleportReservations.empty()) {
			EmptySince.reset();
			return;
		}
		if (!EmptySince) EmptySince = nowSeconds;
		if (nowSeconds - *EmptySince < Settings.ReservedServerIdleSeconds) return;
		// The driver answers with `Stop`, or not at all when somebody was sent
		// here meanwhile. They may be refused at the door, so this asks again
		// after another idle spell rather than once.
		EmptySince = nowSeconds;
		if (Link->Retire()) ENGINE_INFO("server: the reserved server is empty and asked to end");
	}

	bool Server::StartHosts() {
		if (Settings.RemoteWorlds.empty()) {
			return true;
		}

		std::vector<engine::world::WorldSettings> remote;
		remote.reserve(Settings.RemoteWorlds.size());

		for (const std::string &name : Settings.RemoteWorlds)
			remote.push_back(HostedWorldSettings(engine::core::Name(name)));

		if (!OpenHostGate()) {
			return false;
		}
		const size_t started = Driver_->Start(remote);
		if (Gate != nullptr) {
			return true;
		}
		if (started == 0) {
			ENGINE_ERROR("no host could be started for {} world(s)", remote.size());
			return false;
		}

		ENGINE_INFO("started {} host(s) for {} world(s)", started, remote.size());
		return true;
	}

	bool Server::InitialiseHost() {
		auto channel =
			JoinedChannel != nullptr ? std::move(JoinedChannel) : engine::parallel::AdoptInheritedChannel();
		if (channel == nullptr) {
			// A host with no driver is a process that would tick worlds nobody
			// asked for and answer to nobody. Refusing is the honest outcome,
			// and it is also what stops `--host` from looking like a way to run
			// the server with a nicer name.
			ENGINE_ERROR(
				"--host was given but this process was not started with a channel to a driver, and --join "
				"names none to dial"
			);
			return false;
		}

		Link = std::make_unique<engine::world::HostLink>(
			std::move(channel), engine::core::Name(Settings.HostName)
		);

		if (Settings.HostWorlds.empty() && !Settings.AwaitGrants) {
			ENGINE_ERROR("host '{}' was granted no worlds", Settings.HostName);
			return false;
		}

		const bool project = IsProject(Settings.GamePath);
		if (project && !HostProject()) return false;
		if (Settings.AwaitGrants && !PrepareLateWorlds()) return false;
		if (!project)
			for (const std::string &name : Settings.HostWorlds) {
				ProjectPlaces.emplace_back(engine::script::SplitInstanceName(name).Place);
				engine::world::WorldSettings world;
				world.Name = engine::core::Name(name);
				world.TickRate = Settings.TickRate;
				world.PhysicsTickRate = Settings.PhysicsTickRate;
				world.ReplicationTickRate = Settings.ReplicationTickRate;

				const engine::world::WorldId id = Worlds().Create(world);
				if (!id.IsValid()) {
					ENGINE_ERROR("host '{}' could not create world '{}'", Settings.HostName, name);
					return false;
				}

				bool built = false;
				const auto status = Worlds().Enter(
					id, [this, &built](engine::ecs::Store &store, engine::ecs::Scheduler &systems) {
						built = BuildWorld(store, systems);
					}
				);
				if (status != engine::world::WorldStatus::Ok || !built) return false;

				// The first world granted is the one `Enter` reaches. A host holds
				// several and a caller outside it addresses them by name, so this
				// is a convenience rather than a distinction the host makes.
				if (!PrimaryWorld.IsValid()) {
					PrimaryWorld = id;
				}
			}

		if (!StartScripts()) {
			return false;
		}

		// With no world there is nothing to serve. The first grant opens the port.
		if (PrimaryWorld.IsValid() && !BeginListening()) {
			return false;
		}

		engine::world::HostFrame ready;
		if (Settings.HostTickExchange) {
			HostExchange = std::make_unique<engine::world::TickExchangeHost>(Worlds());
			if (Split) {
				HostExchange->SetShardOpener(ShardOpening());
				HostExchange->SetShardTransfers(engine::scene::ShardTransfers());
			}
			PublishedHostFrame = 0;
		}
		ready.Signal = engine::world::HostSignal::Ready;
		ready.Port = ListeningOn().Port;
		Link->Send(ready);

		Running = true;
		ENGINE_INFO(
			"host '{}' holding {} world(s) at {:.1f} Hz",
			Settings.HostName,
			Settings.HostWorlds.size(),
			Settings.TickRate
		);
		return true;
	}

	bool Server::ServiceLink() {
		if (Link == nullptr) {
			return true;
		}

		Frames.clear();
		if (!Worlds().TickExchangeFrameOpen()) {
			Frames.swap(DeferredHostFrames);
			DeferredHostFrames.clear();
			DeferredHostBytes = 0;
		}
		Link->Receive(Frames);

		bool asked = false;
		for (const engine::world::HostFrame &frame : Frames) {
			if (Worlds().TickExchangeFrameOpen() &&
				frame.Signal != engine::world::HostSignal::TickExchangeCommand &&
				frame.Signal != engine::world::HostSignal::Stop) {
				engine::core::ByteWriter encoded;
				engine::world::WriteHostFrame(encoded, frame);
				constexpr size_t MAXIMUM_DEFERRED_BYTES = 32u * 1024u * 1024u;
				if (DeferredHostFrames.size() >= 64 ||
					encoded.Size() > MAXIMUM_DEFERRED_BYTES - DeferredHostBytes) {
					asked = true;
					break;
				}
				DeferredHostBytes += encoded.Size();
				DeferredHostFrames.push_back(frame);
				continue;
			}
			switch (frame.Signal) {
			case engine::world::HostSignal::TickExchangeCommand: {
				if (!HostExchange) {
					ENGINE_ERROR(
						"host '{}' received phases without phase-controlled launch", Settings.HostName
					);
					asked = true;
					break;
				}
				// Its worlds are built by now, and no script of a shard has run.
				if (Split && !Recorder_ && !BeginRecording()) {
					asked = true;
					break;
				}
				engine::world::HostFrame response;
				response.Signal = engine::world::HostSignal::TickExchangeResult;
				response.ExchangeResult = HostExchange->Handle(frame.ExchangeCommand);
				if (Recorder_) Recorder_->NoteCommand(frame.ExchangeCommand, response.ExchangeResult.Success);
				const auto operation = frame.ExchangeCommand.Operation;
				if (operation == engine::world::TickExchangeOperation::Begin)
					BegunAt = engine::core::Clock::Seconds();
				if (response.ExchangeResult.Success && PublishedHostFrame != frame.ExchangeCommand.Frame &&
					(operation == engine::world::TickExchangeOperation::End ||
					 operation == engine::world::TickExchangeOperation::Cancel)) {
					HostFrameFinished = true;
					// Queue gathered bus traffic before acknowledging the frame, so
					// arrival timing cannot move this batch past the next driver barrier.
					if (!Link->SendTraffic(Worlds().LastTraffic()) ||
						!Link->Heartbeat(
							Worlds().StatisticsOf(PrimaryWorld).Ticks,
							Worlds().StatisticsOf(PrimaryWorld).LastTickMilliseconds
						)) {
						asked = true;
						break;
					}
					PublishedHostFrame = frame.ExchangeCommand.Frame;
				}
				if (!Link->Send(response)) asked = true;
				break;
			}
			case engine::world::HostSignal::Stop:
				// Noted rather than acted on here: the tick that is already
				// underway finishes, and what this host owes goes up with it.
				asked = true;
				break;

			case engine::world::HostSignal::Deliveries:
				for (const engine::world::HostDelivery &delivery : frame.Deliveries) {
					if (Recorder_) Recorder_->NoteDelivery({{}, delivery.World, delivery.Message});
					if (!Worlds().Deliver(delivery.World, delivery.Message)) {
						ENGINE_WARN(
							"host '{}': a delivery for '{}', which is not one of mine.",
							Settings.HostName,
							delivery.World.Text()
						);
					}
				}
				break;

			case engine::world::HostSignal::Presentation:
				(void)Worlds().AcceptPresentationFromDriver(frame.Presentation);
				break;
			case engine::world::HostSignal::PresentationBindings:
				// Only a rendering host consumes presentation endpoint bindings.
				break;
			case engine::world::HostSignal::PresentationRoutes: {
				const auto retained = PortalRouteWorlds.size();
				for (const auto &address : frame.Directory.Endpoints) {
					const engine::core::Name name(address.World);
					if (Worlds().Find(name).IsValid()) continue;
					engine::world::WorldSettings settings;
					settings.Name = name;
					const auto remote =
						Worlds().CreateRemote(settings, engine::core::Name("presentation-driver"));
					if (remote.IsValid()) PortalRouteWorlds.push_back(remote);
				}
				if (Worlds().AcceptPresentationRoutesFromDriver(frame.Directory) !=
					engine::world::PresentationStatus::Ok) {
					for (size_t index = retained; index < PortalRouteWorlds.size(); index++) {
						(void)Worlds().Destroy(PortalRouteWorlds[index]);
					}
					PortalRouteWorlds.resize(retained);
					break;
				}
				std::erase_if(PortalRouteWorlds, [&](const auto remote) {
					const auto name = Worlds().NameOf(remote).Text();
					if (std::any_of(
							frame.Directory.Endpoints.begin(),
							frame.Directory.Endpoints.end(),
							[&](const auto &address) { return address.World == name; }
						))
						return false;
					(void)Worlds().Destroy(remote);
					return true;
				});
				break;
			}

			case engine::world::HostSignal::Checkpoint:
				// Whole or not is settled when the grant it goes with arrives.
				(void)Arriving.Add(frame.Piece);
				break;

			case engine::world::HostSignal::Grant:
				if (!TakeGrant(frame.World, frame.Tick)) asked = true;
				break;

			case engine::world::HostSignal::PresentationDirectory:
			case engine::world::HostSignal::TickExchangeResult:
			case engine::world::HostSignal::Granted:
			case engine::world::HostSignal::GrantRefused:
			case engine::world::HostSignal::Traffic:
			case engine::world::HostSignal::Ready:
			case engine::world::HostSignal::Heartbeat:
			case engine::world::HostSignal::Faulted:
			case engine::world::HostSignal::Retire:
				// Host to driver only. A driver sending one is a driver with a
				// bug, and acting on it would hide that.
				ENGINE_WARN(
					"host '{}': a driver sent a {} frame, which only a host sends.",
					Settings.HostName,
					engine::world::Describe(frame.Signal)
				);
				break;
			}
		}

		if (asked || !Link->Connected()) {
			if (HostExchange) HostExchange->Disconnect();
			DeferredHostFrames.clear();
			DeferredHostBytes = 0;
			Worlds().RetirePresentationHost(engine::core::Name("presentation-driver"));
			(void)Worlds().ClosePresentation(PortalSessionEndpoint);
			PortalSessionEndpoint = {};
			PortalLeases = {};
			PortalDepartures.clear();
			DriverPresentationOutbound.clear();
			for (const auto remote : PortalRouteWorlds)
				(void)Worlds().Destroy(remote);
			PortalRouteWorlds.clear();
			if (Link->Connected()) {
				(void)Link->PublishPresentationDirectory(Worlds().LocalPresentationDirectory());
				return false;
			}
			// The driver is gone. Continuing would leave worlds ticking with
			// nobody to answer their bus requests and nobody to stop them,
			// which is the orphan a supervisor exists to prevent.
			ENGINE_WARN("host '{}': the driver went away.", Settings.HostName);
			return false;
		}

		if (Worlds().TickExchangeFrameOpen()) return true;
		if (!Link->PublishPresentationDirectory(Worlds().LocalPresentationDirectory())) return true;
		if (DriverPresentationOutbound.empty()) {
			DriverPresentationOutbound = Worlds().TakePresentationOutbound();
		}
		size_t sent = 0;
		for (const auto &outgoing : DriverPresentationOutbound) {
			const auto &message = outgoing.Message;
			if (Worlds().LookupPresentation(
					Worlds().Find(engine::core::Name(message.From.World)), message.From.Channel
				) != message.From ||
				Worlds().LookupPresentation(
					Worlds().Find(engine::core::Name(message.To.World)), message.To.Channel
				) != message.To) {
				++sent;
				continue;
			}
			if (!Link->SendPresentation(message)) break;
			++sent;
		}
		DriverPresentationOutbound.erase(
			DriverPresentationOutbound.begin(), DriverPresentationOutbound.begin() + sent
		);
		return true;
	}

	bool Server::BeginRecording() {
		if (Settings.RecordPath.empty()) {
			return true;
		}

		Recorder_ = std::make_unique<engine::world::Recorder>();
		if (!Recorder_->Begin(Worlds())) {
			ENGINE_ERROR("the world cannot be snapshotted, so it cannot be recorded");
			return false;
		}

		ENGINE_INFO("recording to {}", Settings.RecordPath.string());
		if (Replayer_ == nullptr && !Settings.ScriptAccess.IsEmpty())
			ENGINE_WARN(
				"scripts may reach other machines and what those answer is not recorded, so a replay of this "
				"run reaches none and is not checked against how it ended"
			);
		return true;
	}

	void Server::Shutdown() {
		if (HostExchange) HostExchange->Disconnect();
		PlayerPresentations.clear();
		StopPresentationProducer();
		if (Driver_ != nullptr && !Replayer_ && !IsHost() && !FlushDataStore()) {
			ENGINE_ERROR("could not flush the configured DataStore during shutdown");
		}

		if (Recorder_ && Recorder_->Recording_() && !Settings.RecordPath.empty()) {
			// No end state for a server that listens, or whose scripts reach
			// other machines: what arrived is not recorded, and serving it leaves rows a
			// replay never has.
			const bool heardOutside =
				Settings.Listening || (Replayer_ == nullptr && !Settings.ScriptAccess.IsEmpty());
			if (!heardOutside && (!Replayer_ || Replayer_->RecordedEnd())) {
				Recorder_->End(Worlds());
			}
			engine::core::ByteWriter writer;
			if (Recorder_->Write(writer) && WriteFile(Settings.RecordPath, writer.Bytes())) {
				ENGINE_INFO("wrote {} barrier(s) to {}", Recorder_->Barriers(), Settings.RecordPath.string());
			} else {
				ENGINE_ERROR("could not write the recording to '{}'", Settings.RecordPath.string());
			}
		}

		HostExchange.reset();
		Gate.reset();
		JoinedChannel.reset();
		if (Link != nullptr) {
			Link->Close();
			Link.reset();
		}

		if (Discovery != nullptr) {
			// Best effort and unacknowledged: a process shutting down has
			// nothing to wait for, and the rendezvous point's expiry is what
			// makes a host that crashed indistinguishable from one that was
			// killed. This only makes the common case tidy.
			Discovery->Withdraw(0.0);
			Discovery.reset();
		}

		Running = false;
		Recorder_.reset();
		Replayer_.reset();

		// The listener before the socket it borrows, and both before the driver
		// whose worlds it reads. A listener outliving its transport is a
		// dangling reference in a destructor, which is the least debuggable
		// place for one.
		Replication.reset();
		Following.reset();
		AdmissionReplies.clear();
		PortalLeases = {};
		PortalDepartures.clear();
		NextPortalAttempt = 1;
		PortalSessionEndpoint = {};
		DriverPresentationOutbound.clear();
		PortalRouteWorlds.clear();
		if (Socket != nullptr) {
			Socket->Close();
			Socket.reset();
		}

		ReplicationObservationControlHook.Close();
		NetworkControlHook.Close();
		FactoryPackageControlHook.Close();
		FactoryCameraRenderingControlHook.Close();
		FactoryPhysicsControlHook.Close();
		FactorySceneControlHook.Close();
		FactoryLifecycleControlHook.Close();
		ProductControlHook.Close();
		for (auto hook = BuiltinControlHooks.rbegin(); hook != BuiltinControlHooks.rend(); ++hook)
			hook->Close();
		BuiltinControlHooks.clear();
		// Runtime cleanup detaches hooks from its borrowed store.
		Runtimes.clear();
		DataFactory.reset();
		Driver_.reset();
		DataStorePersistence.reset();
		DataStoreReady = false;
		engine::parallel::Jobs::Stop();
	}

	void Server::Stop() {
		StopRequested.store(true);
	}

	bool Server::Enter(const std::function<void(engine::ecs::Store &)> &body) {
		if (!Driver_ || !PrimaryWorld.IsValid()) {
			return false;
		}
		return Worlds().Enter(PrimaryWorld, body) == engine::world::WorldStatus::Ok;
	}

	RunSummary Server::Run() {
		RunSummary summary;
		if (!Running) {
			return summary;
		}

		const double budget = 1.0 / Settings.TickRate;
		const auto budgetNanoseconds = static_cast<uint64_t>(budget * 1e9);
		const auto delta = static_cast<float>(budget);

		const uint64_t started = engine::core::Clock::Nanoseconds();
		uint64_t nextTickAt = started;
		double totalTickSeconds = 0.0;

		// Every loop iteration's cost, for the percentiles below. This is one
		// simulation tick for a local world and one coordination frame when main
		// observes a remote world. Four bytes per reading keeps long runs bounded.
		std::vector<float> tickMilliseconds;
		size_t droppedSpans = 0;
		uint64_t lastMetricsReport = started;
		uint64_t lastDataStoreFlush = started;

		uint64_t lastObservedTick = 0;
		uint64_t cumulativeObservedTicks = 0;
		uint64_t lastHostMetricsReport = started;
		uint64_t hostTrafficAcceptedWindow = 0;
		uint64_t hostDeliveriesSentWindow = 0;
		uint64_t hostDeliveriesDroppedWindow = 0;
		std::vector<std::pair<engine::core::Name, uint16_t>> reportedReadyHosts;
		reportedReadyHosts.reserve(Settings.RemoteWorlds.size());
		const auto ticksSoFar = [this, &lastObservedTick, &cumulativeObservedTicks] {
			const uint64_t observed = !Worlds().IsRemote(PrimaryWorld)
										  ? Worlds().StatisticsOf(PrimaryWorld).Ticks
										  : Driver_->Hosts().StatusOf(Worlds().HostOf(PrimaryWorld)).Tick;
			// A restarted host begins again at zero. Keep the run's tick axis
			// monotonic so a budget still terminates and window filenames never
			// move backward and overwrite an earlier capture.
			cumulativeObservedTicks += observed >= lastObservedTick ? observed - lastObservedTick : observed;
			lastObservedTick = observed;
			return cumulativeObservedTicks;
		};

		// Why this run can never reach its tick budget, or empty while it can.
		// Nothing restarts a faulted world, here or in a host, so its clock stays
		// where it is. A primary world no host will take again is as stuck.
		const auto stoppedFor = [this]() -> std::string {
			const auto faulted = [](engine::core::Name world, uint64_t tick) {
				return "world '" + std::string(world.Text()) + "' faulted on tick " + std::to_string(tick);
			};
			if (Worlds().Statistics().Faulted > 0) {
				for (const engine::world::WorldId id : Worlds().Worlds()) {
					if (Worlds().StateOf(id) == engine::world::WorldState::Faulted) {
						return faulted(Worlds().NameOf(id), Worlds().StatisticsOf(id).Ticks);
					}
				}
			}
			const engine::world::Supervisor &hosts = Driver_->Hosts();
			if (!hosts.HeldDown().empty()) {
				const engine::core::Name world = hosts.HeldDown().front();
				return faulted(world, hosts.StatusOf(Worlds().HostOf(Worlds().Find(world))).Tick);
			}
			if (Worlds().IsRemote(PrimaryWorld)) {
				for (const engine::world::WorldPlacement &placed : Driver_->Placements()) {
					if (placed.HeldDown && placed.World == Worlds().NameOf(PrimaryWorld)) {
						return "world '" + std::string(placed.World.Text()) + "' lost its hosts";
					}
				}
			}
			return {};
		};
		size_t reportedFaults = 0;
		uint64_t lastProfileWindowTick = 0;
		uint64_t factoryControlFrames = 0;

		// Collection has to be on for there to be a tree to fold, and asking for
		// the profile is what says so - `--graph` is the other way in and the
		// two do not have to be given together.
		if (!Settings.ProfilePath.empty()) {
			engine::core::FrameGraph::SetEnabled(true);
			engine::core::FrameGraph::SetFoldingEnabled(true);
		}

		// A child host shares its driver's terminal, and two readers would each
		// get half of the keys.
		if (Settings.WatchFrames) Profiler->Start(!IsHost());

		// From the first tick rather than from when somebody asks, because a
		// slope is only as good as the window under it and a host's first
		// minute is when it decides what it is going to hold.
		if (!Settings.HeapReport.empty()) {
			engine::core::HeapProfile::SetSamplingEnabled(true);
			if (!engine::core::HeapProfile::IsCompiledIn()) {
				ENGINE_WARN(
					"--heap-report was given and this build has no allocator hooks. Configure with "
					"MONO_HEAP_PROFILE=ON, the dev preset, or the -dev archive of this release."
				);
			}
		}

		if (Settings.DashboardPort >= 0 && !IsHost()) {
			const double rate = Settings.TickRate;
			if (Web.Start(
					{.Port = static_cast<uint16_t>(Settings.DashboardPort),
					 .Program = "server",
					 .Unit = "tick",
					 .BudgetMilliseconds = rate > 0.0 ? static_cast<float>(1000.0 / rate) : 0.0f}
				)) {
				engine::core::FrameGraph::SetEnabled(true);
				// A benchmark reads each tick's spans as soon as it ends.
				engine::core::FrameGraph::SetBackgroundAnalysis(Settings.BenchmarkReport.empty());
			}
		}

		if (Settings.ControlPort >= 0) {
			ConfigureControlHooks();
			if (ControlServer.Start(static_cast<uint16_t>(Settings.ControlPort))) {
				ENGINE_INFO(
					"control: listening on 127.0.0.1:{} - {} tools",
					ControlServer.Port(),
					ControlSurface.Count()
				);
			} else if (Settings.DataFactory) {
				// This host has no other creation route. Entering its empty loop
				// without the required MCP listener would be a live process that
				// can never receive work.
				ENGINE_ERROR("server data-factory could not start its required MCP listener");
				summary.Failed = true;
				Running = false;
				return summary;
			}
		}

		// Once, and here rather than in the constructor: the game file is
		// loaded and the socket is bound by now, and both are what the first
		// card says.
		StartDiscord();

		using engine::core::BenchmarkSchedule;
		using engine::core::BenchmarkState;
		const bool benchmarking = !Settings.BenchmarkReport.empty();
		engine::core::BenchmarkReport benchmark;
		BenchmarkSchedule schedule(Settings.BenchmarkWarmup);
		const auto benchmarkRunStarted = std::chrono::steady_clock::now();
		bool measuring = false;
		// Set when the measured time is over.
		std::optional<BenchmarkState> measured;
		std::vector<engine::core::BenchmarkMetric> totals;
		uint64_t benchmarkInitialOverruns = 0;
		// What every connection carried so far, added up.
		const auto carried = [this] {
			engine::net::ConnectionStats all;
			if (!Replication) return all;
			for (const auto &one : Replication->Links()) {
				all.BytesSent += one.Link.BytesSent;
				all.PacketsSent += one.Link.PacketsSent;
				all.BytesReceived += one.Link.BytesReceived;
				all.PacketsReceived += one.Link.PacketsReceived;
			}
			return all;
		};
		engine::net::ConnectionStats initialLinks;
		if (benchmarking) {
			engine::core::FrameGraph::SetEnabled(true);
			engine::core::HeapProfile::SetSamplingEnabled(true);
		}
		// The update profiler goes by who reads it now, and is switched here alone.
		bool reportingUpdates = false;
		const auto followUpdates = [&] {
			using engine::core::DeltaProfile;
			const double elapsed =
				static_cast<double>(engine::core::Clock::Nanoseconds() - started) / 1'000'000'000.0;
			const bool begins =
				!Settings.UpdatesReport.empty() && !reportingUpdates && elapsed >= Settings.UpdatesAfter;
			reportingUpdates = reportingUpdates || begins;
			DeltaProfile::SetEnabled(
				Profiler->IsRunning() || Web.IsRunning() || reportingUpdates || UpdatesAsked ||
				(benchmarking && schedule.CountsUpdates())
			);
			// Another reader may have collected since the start, and the report leaves that out.
			if (begins) DeltaProfile::Reset();
		};
		followUpdates();

		while (Running && !StopRequested.load()) {
			if (Settings.ParentProcess != 0 && engine::parallel::ParentGone()) {
				ENGINE_INFO("server: the process that started this one has ended; stopping");
				break;
			}
			const uint64_t tickStarted = engine::core::Clock::Nanoseconds();

			engine::core::FrameGraph::BeginFrame();

			// **Between the frame's start and its work**, which is where the
			// editor pumps it too: a tool that writes a property is doing what a
			// hand on the mouse does, so it lands at the same point in the loop.
			if (ControlServer.IsRunning()) {
				ControlServer.Pump([this](const std::string &line) { return ControlSurface.Answer(line); });
				FollowHookConsumers();
			}

			if (!Settings.ObserveDirectory.empty()) {
				if (!Observations) {
					Observations = std::make_unique<ObservationSink>();
					if (!Observations->Open(
							Settings.ObserveDirectory,
							IsHost() ? Settings.HostName : std::string("driver"),
							Settings.ObserveTrace
						))
						Settings.ObserveDirectory.clear();
				}
				Observations->Attach(Worlds());
			}

			// Beside the control surface and for its reason: telling Discord
			// how many people are on changes nothing a recorded run has to
			// reproduce, so it belongs where the frame is bookkept rather than
			// where the world is simulated.
			PumpDiscord(engine::core::Clock::Seconds());

			TellPages();

			// Beside the control surface, and for the same reason it is here:
			// content delivery is not part of the tick. A fetch that completes
			// between two ticks changes nothing a recorded run would have to
			// reproduce, so it is pumped where the frame is
			// bookkept rather than where the world is simulated, and
			// `just determinism` is unaffected by whether anyone is fetching.
			if (ContentService) {
				ContentService->Pump(
					static_cast<uint64_t>(engine::core::Clock::Nanoseconds() / 1'000'000'000ull)
				);
			}

			// Persistence is host work rather than simulation work. The in-memory
			// router remains the tick's deterministic authority; this bounded flush
			// copies it between ticks and writes only when a record changed.
			if (!Settings.DataStoreRoot.empty() && !Replayer_ && !IsHost() &&
				tickStarted - lastDataStoreFlush >= 1'000'000'000ull) {
				lastDataStoreFlush = tickStarted;
				(void)FlushDataStore();
			}

			// A factory starts with no compatibility world. Its control frames are
			// bounded even though no world clock exists yet, so CI and a caller's
			// explicit --ticks or --seconds limits cannot wait forever for MCP.
			if (Settings.DataFactory && !PrimaryWorld.IsValid()) {
				const double elapsed = static_cast<double>(tickStarted - started) / 1e9;
				if ((Settings.MaximumTicks >= 0 &&
					 factoryControlFrames >= static_cast<uint64_t>(Settings.MaximumTicks)) ||
					(Settings.Seconds > 0.0 && elapsed >= Settings.Seconds)) {
					engine::core::FrameGraph::EndFrame();
					break;
				}
				++factoryControlFrames;
				engine::core::FrameGraph::EndFrame();
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
				continue;
			}

			// A host without a world has nothing to tick. It answers its driver and
			// waits to be given one.
			if (IsHost() && !PrimaryWorld.IsValid()) {
				const double nowSeconds = static_cast<double>(tickStarted) / 1e9;
				if (nowSeconds - IdleBeatAt >= 1.0) {
					IdleBeatAt = nowSeconds;
					Link->Heartbeat(0);
				}
				const bool linked = ServiceLink();
				engine::core::FrameGraph::EndFrame();
				if (!linked || (Settings.Seconds > 0.0 &&
								static_cast<double>(tickStarted - started) / 1e9 >= Settings.Seconds)) {
					break;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
				continue;
			}

			if (Replayer_) {
				// The recording decides the frame time as well as the traffic:
				// replaying with a different one would run a different number
				// of ticks and stop being the same run.
				if (!(HostExchange ? Replayer_->Step(Worlds(), *HostExchange) : Replayer_->Step(Worlds()))) {
					summary.Failed = summary.Failed || Replayer_->Diverged();
					const auto recorded = Replayer_->RecordedEnd();
					if (recorded && engine::world::FingerprintOf(Worlds()) != recorded) {
						ENGINE_ERROR("the replay did not reach the state the recorded run ended in");
						summary.Failed = true;
					}
					engine::core::FrameGraph::EndFrame();
					break;
				}
				if (Recorder_) {
					// The recorded delta, not this run's. Capturing a measured
					// one would write a file that differs from its source in
					// every barrier for a reason that has nothing to do with
					// whether the replay was faithful.
					Recorder_->Capture(Worlds(), Replayer_->LastFrameSeconds());
				}
			} else {
				// Before the tick, so what the driver decided last barrier is
				// in the inboxes by the time the systems that read them run.
				HostFrameFinished = false;
				bool linked = true;
				do {
					// Pump while waiting at frame boundaries; open coordinated frames defer image traffic.
					PumpPresentationProducer();
					linked = ServiceLink();
					if (!linked || !HostExchange || HostFrameFinished) break;
					if (StopRequested.load()) {
						HostExchange->Disconnect();
						linked = false;
						break;
					}
					(void)StopServingWithoutDriver(engine::core::Clock::Seconds());
					ENGINE_PROFILE_CAT("host driver phase wait", engine::core::ProfileCategory::Idle);
					Link->Wait(std::chrono::milliseconds(1));
				} while (true);
				if (!linked) {
					engine::core::FrameGraph::EndFrame();
					break;
				}

				// A fixed delta, not the measured one. A tick is a function of
				// its state and its inbox; feeding it real elapsed time would
				// make a recorded run unreplayable and every physics result
				// machine-dependent.
				// A phase-controlled host has already completed the driver's frame.
				// Other deployments start their fixed frame through Driver here.
				if (!HostExchange) {
					const double nowSeconds = static_cast<double>(engine::core::Clock::Nanoseconds()) / 1e9;
					PumpHostGate(nowSeconds);
					Driver_->Tick(delta, nowSeconds);
				}
				if (Observations) Observations->Collect(Worlds());

				if (Link == nullptr && !Settings.RemoteWorlds.empty()) {
					const engine::world::DriverStatistics &driverStats = Driver_->Statistics();
					hostTrafficAcceptedWindow += driverStats.TrafficAccepted;
					hostDeliveriesSentWindow += driverStats.DeliveriesSent;
					hostDeliveriesDroppedWindow += driverStats.DeliveriesDropped;
					const uint64_t hostNow = engine::core::Clock::Nanoseconds();
					for (const engine::world::HostStatus &host : Driver_->Hosts().Hosts()) {
						if (!host.Ready || host.Port == 0 || host.Worlds.size() != 1) continue;
						// By port as well, because a host that came back has another.
						const std::pair reached(host.Name, host.Port);
						if (std::find(reportedReadyHosts.begin(), reportedReadyHosts.end(), reached) ==
							reportedReadyHosts.end()) {
							reportedReadyHosts.push_back(reached);
							ENGINE_INFO(
								"host-ready host={} world={} port={}",
								host.Name.Text(),
								host.Worlds.front().Text(),
								host.Port
							);
						}
					}

					if (Settings.MetricsReportSeconds > 0.0 &&
						static_cast<double>(hostNow - lastHostMetricsReport) / 1e9 >=
							Settings.MetricsReportSeconds) {
						lastHostMetricsReport = hostNow;
						ENGINE_INFO(
							"host-bus-window accepted={} sent={} dropped={}",
							hostTrafficAcceptedWindow,
							hostDeliveriesSentWindow,
							hostDeliveriesDroppedWindow
						);
						hostTrafficAcceptedWindow = 0;
						hostDeliveriesSentWindow = 0;
						hostDeliveriesDroppedWindow = 0;
						for (const engine::world::HostStatus &host : Driver_->Hosts().Hosts()) {
							if (!host.Ready || host.Worlds.size() != 1) continue;
							ENGINE_INFO(
								"host-metric host={} world={} tick={} tick-ms={:.3f}",
								host.Name.Text(),
								host.Worlds.front().Text(),
								host.Tick,
								host.Milliseconds
							);
						}
					}
				}
				// Journal I/O is deliberately outside `Driver::Tick`; an acknowledgement affects the next
				// tick.
				(void)FlushPortalTransferDecisions();
				if (Recorder_) {
					Recorder_->Capture(Worlds(), delta);
				}

				if (Link != nullptr && !HostExchange) {
					// A federated universe collects and orders its worlds'
					// requests without applying them, so this is exactly what a
					// driver's barrier would have had.
					Link->SendTraffic(Worlds().LastTraffic());

					// The world's own cumulative count, not the universe's
					// per-barrier one. A driver watching this for a host that
					// is wedged rather than dead needs a number that only ever
					// goes up.
					// The tick cost travels with the count. A driver cannot
					// time another address space, so what it graphs for this
					// host is the number measured here and sent.
					Link->Heartbeat(
						Worlds().StatisticsOf(PrimaryWorld).Ticks,
						Worlds().StatisticsOf(PrimaryWorld).LastTickMilliseconds
					);
				}

				// After the heartbeat, which carries the tick it faulted on. A driver
				// keeps one entry a world, so naming them all again is harmless.
				if (Link != nullptr && Worlds().Statistics().Faulted != reportedFaults) {
					reportedFaults = Worlds().Statistics().Faulted;
					for (const engine::world::WorldId id : Worlds().Worlds()) {
						if (Worlds().StateOf(id) != engine::world::WorldState::Faulted) continue;
						engine::world::HostFrame fault;
						fault.Signal = engine::world::HostSignal::Faulted;
						fault.World = Worlds().NameOf(id);
						fault.Tick = Worlds().StatisticsOf(id).Ticks;
						(void)Link->Send(fault);
					}
				}
			}

			// Presentation is a separate call because a *client* renders one
			// world while the rest keep simulating. A headless server has no
			// such choice: `PreRender` is where deriving what to send lives -
			// the same shape as deriving what to draw - so it runs every tick,
			// with an alpha of zero because nothing here interpolates. A factory
			// all-systems pause covers PreRender too: snapshot and lifecycle work
			// must not cause a hidden presentation-side mutation.
			const bool factoryPaused =
				DataFactory && DataFactory->AllSystemsPaused(Worlds().NameOf(PrimaryWorld).Text());
			if (factoryPaused) {
				engine::core::Metrics::Count("server.data-factory.presentation.skipped", 1);
			} else {
				// A replay runs at the recorded rate, whatever this process was given.
				Worlds().Present(PrimaryWorld, Replayer_ ? Replayer_->LastFrameSeconds() : delta, 0.0f);
			}

			// After presentation, because that is the phase this comment has
			// always said replication extraction belongs to, and before the next
			// tick clears the change bits it reads.
			//
			// A replay does not serve clients: a recording reproduces a run, and
			// a run that also streamed would depend on whether anybody was
			// connected - which is exactly the kind of input that stops a replay
			// being byte-identical.
			if (!Replayer_) {
				// Admission routes and image traffic use the presentation bus between ticks.
				if (!Link) Driver_->PumpPresentation(static_cast<double>(tickStarted) / 1e9);
				ServeClients(static_cast<double>(tickStarted) / 1e9);
				PumpPresentationProducer();
				PumpPlayerPresentation(static_cast<double>(tickStarted) / 1e9);

				// **After serving, so a client that joined this tick counts as
				// occupancy before anything decides the world is empty.** Not on
				// the replay path for the same reason `ServeClients` is not: a
				// recording reproduces a run, and suspending against wall time
				// would make it depend on how long the replay took.
				UpdateWorldLifecycle(static_cast<double>(tickStarted) / 1e9);
				SendCheckpoints(static_cast<double>(tickStarted) / 1e9);
			}

			engine::core::FrameGraph::EndFrame();
			ENGINE_PROFILE_FRAME();
			// Every world's tick has joined by here, so none is cut in two.
			engine::core::DeltaProfile::EndFrame();
			Profiler->AfterTick(Worlds());
			if (Web.Due()) SampleDashboard();

			// **Counted, because a partial flamegraph must not look complete.**
			// The collector's per-frame budgets are `MAXIMUM_SPANS` and
			// `MAXIMUM_DEPTH`, and a host with hundreds of clients on it is
			// exactly the run that can reach the first. A capture that quietly
			// lost a subtree is a capture that reports the wrong hot path.
			droppedSpans += engine::core::FrameGraph::Dropped();

			const uint64_t tickEnded = engine::core::Clock::Nanoseconds();
			const auto spent = static_cast<double>(tickEnded - tickStarted) / 1e9;
			if (benchmarking && !measured) {
				const auto phase = schedule.Advance(
					std::chrono::duration<double>(std::chrono::steady_clock::now() - benchmarkRunStarted)
						.count(),
					!Settings.BenchmarkWaitForClient || (Replication && Replication->Carrying() > 0)
				);
				if (phase == BenchmarkSchedule::Phase::Failed) {
					ENGINE_ERROR(
						"benchmark: no client was admitted within {:.0f} seconds, or it left again",
						BenchmarkSchedule::LONGEST_WAIT_SECONDS
					);
					summary.Failed = true;
					break;
				}
				if (measuring) {
					benchmark.AddTurn(
						engine::core::FrameGraph::Spans(),
						spent * 1000.0,
						engine::core::FrameGraph::Dropped(),
						engine::core::FrameGraph::OffThreadDropped()
					);
					benchmark.EndFrame();
				} else if (phase == BenchmarkSchedule::Phase::Measuring) {
					measuring = true;
					benchmarkInitialOverruns = summary.Overruns;
					initialLinks = carried();
					benchmark.Begin(BenchmarkState::Read(true));
				}
			}
			// After the benchmark took what was counted, and before it measures.
			followUpdates();

			totalTickSeconds += spent;
			tickMilliseconds.push_back(static_cast<float>(spent * 1000.0));
			summary.SlowestTickMilliseconds =
				std::max(summary.SlowestTickMilliseconds, static_cast<float>(spent * 1000.0));

			// From the local world or the primary world's host heartbeat. The loop
			// does not invent a simulation tick for coordination work on main.
			const uint64_t ticks = ticksSoFar();

			// **A cumulative sample, not a second collector.** `WriteFolded` reads
			// the running total without resetting it, so this is the same call the
			// shutdown block below makes, just made early and repeatedly. Two
			// samples N ticks apart subtract into that window's folded stacks -
			// `scripts/flamegraph.py --average` does the subtracting - so nothing
			// here has to track a window's spans on its own. A remote heartbeat may
			// repeat or skip a count, so crossing an interval writes once at the
			// observed tick instead of requiring an exact modulo match.
			if (Settings.ProfileWindowTicks > 0 && !Settings.ProfilePath.empty() && ticks > 0 &&
				ticks - lastProfileWindowTick >= Settings.ProfileWindowTicks) {
				lastProfileWindowTick = ticks;
				const std::filesystem::path window =
					Settings.ProfilePath.parent_path() /
					(Settings.ProfilePath.stem().string() + ".window" + std::to_string(ticks) +
					 Settings.ProfilePath.extension().string());
				engine::core::FrameGraph::WriteFolded(window);
			}

			// After the tick, so a reading covers whole ticks. Sampling inside
			// one would catch every scratch buffer the simulation holds for the
			// length of a tick and report the sawtooth as the shape of the heap.
			if (engine::core::HeapProfile::SampleIfDue()) Profiler->AfterHeapSample();

			// **Against wall time rather than against a tick count**, because
			// the interval somebody typed is in seconds and an unpaced run does
			// four hundred ticks a second. Off unless a run asked for it; the
			// report at shutdown below is not gated the same way.
			if (Settings.MetricsReportSeconds > 0.0 &&
				static_cast<double>(tickEnded - lastMetricsReport) / 1e9 >= Settings.MetricsReportSeconds) {
				lastMetricsReport = tickEnded;
				ReportMetrics("running");
			}

			// A run with a tick budget is a check, so a world that stopped fails it.
			// A run without one goes on for the worlds that are still well, and a
			// replay ends with its file.
			if (Settings.MaximumTicks >= 0 && !Replayer_) {
				if (const std::string reason = stoppedFor(); !reason.empty()) {
					ENGINE_ERROR("{}, which ends this run of {} tick(s)", reason, Settings.MaximumTicks);
					summary.Failed = true;
					break;
				}
			}
			if (Settings.MaximumTicks >= 0 && ticks >= static_cast<uint64_t>(Settings.MaximumTicks)) {
				break;
			}

			const double elapsed = static_cast<double>(tickEnded - started) / 1e9;
			if (Settings.Seconds > 0.0 && elapsed >= Settings.Seconds) {
				break;
			}
			if (measuring && !measured && schedule.Measured() >= Settings.BenchmarkSeconds) {
				measured = BenchmarkState::Read(false, schedule.Measured());
				totals = {
					{"tick_overruns", static_cast<double>(summary.Overruns - benchmarkInitialOverruns)}
				};
				if (Replication) {
					// A client that left took its totals with it, which fails a run that waited for it.
					const engine::net::ConnectionStats links = carried();
					const auto since = [&](uint64_t engine::net::ConnectionStats::*total) {
						return links.*total < initialLinks.*total
								   ? 0.0
								   : static_cast<double>(links.*total - initialLinks.*total);
					};
					totals.push_back(
						{"clients_admitted", static_cast<double>(Replication->Stats().Admitted)}
					);
					totals.push_back({"net_sent_bytes", since(&engine::net::ConnectionStats::BytesSent)});
					totals.push_back({"net_sent_packets", since(&engine::net::ConnectionStats::PacketsSent)});
					totals.push_back(
						{"net_received_bytes", since(&engine::net::ConnectionStats::BytesReceived)}
					);
					totals.push_back(
						{"net_received_packets", since(&engine::net::ConnectionStats::PacketsReceived)}
					);
				}
			}
			// The client may still be measuring this server's world, so it is served until it leaves.
			if (measured &&
				(!Settings.BenchmarkWaitForClient || !Replication || Replication->Carrying() == 0)) {
				break;
			}

			if (Settings.Unpaced || Replayer_) {
				// A replay is not paced: it reproduces a run rather than
				// performing one, and sleeping between barriers would only make
				// it take as long as the original did.
				continue;
			}

			// Pace against an absolute schedule rather than sleeping for
			// "budget minus spent". The latter accumulates the sleep's own
			// overshoot, so a server drifts slower than its stated tick rate
			// and nothing in the numbers says why.
			nextTickAt += budgetNanoseconds;
			const uint64_t now = engine::core::Clock::Nanoseconds();
			if (now < nextTickAt) {
				std::this_thread::sleep_for(std::chrono::nanoseconds(nextTickAt - now));
			} else {
				summary.Overruns++;
				// Far behind: give up on catching the missed ticks rather than
				// spiralling. A server that tries to make up a lost second by
				// running thirty ticks back to back falls further behind.
				if (now - nextTickAt > budgetNanoseconds * 4) {
					nextTickAt = now;
				}
			}
		}

		if (benchmarking) {
			const std::array<engine::core::BenchmarkMetric, 1> levels{{{"tick_rate_hz", Settings.TickRate}}};
			const engine::core::BenchmarkRun run{
				.Program = "server",
				.WarmupSeconds = Settings.BenchmarkWarmup,
				.DurationSeconds = schedule.Measured(),
				.RequiredSeconds = Settings.BenchmarkSeconds,
				.Totals = totals,
				.Levels = levels,
			};
			if (summary.Failed || !measured ||
				!benchmark.Write(
					Settings.BenchmarkReport, run, *measured, engine::core::HeapProfile::IsCompiledIn()
				)) {
				ENGINE_ERROR(
					"benchmark: incomplete measurement or could not write '{}'",
					Settings.BenchmarkReport.string()
				);
				summary.Failed = true;
			}
		}

		summary.Ticks = ticksSoFar();
		summary.Seconds = static_cast<double>(engine::core::Clock::Nanoseconds() - started) / 1e9;
		summary.MeanTickMilliseconds =
			!tickMilliseconds.empty()
				? static_cast<float>(totalTickSeconds / static_cast<double>(tickMilliseconds.size()) * 1000.0)
				: 0.0f;

		// Nearest-rank on a sorted copy, for `FrameGraph`'s reason: with
		// thousands of readings an interpolated percentile reports a tick that
		// never happened.
		if (!tickMilliseconds.empty()) {
			std::sort(tickMilliseconds.begin(), tickMilliseconds.end());
			const auto at = [&tickMilliseconds](double fraction) {
				const auto rank =
					static_cast<size_t>(fraction * static_cast<double>(tickMilliseconds.size() - 1) + 0.5);
				return tickMilliseconds[std::min(rank, tickMilliseconds.size() - 1)];
			};
			summary.TickP50Milliseconds = at(0.50);
			summary.TickP95Milliseconds = at(0.95);
			summary.TickP99Milliseconds = at(0.99);
		}

		ENGINE_INFO(
			"{} tick(s) over {:.2f}s · mean {:.3f} ms · slowest {:.3f} ms · {} overrun(s)",
			summary.Ticks,
			summary.Seconds,
			summary.MeanTickMilliseconds,
			summary.SlowestTickMilliseconds,
			summary.Overruns
		);

		// **A separate line, and machine-readable on purpose.** `just stress`
		// scrapes it: the harness measures what a client saw and cannot see a
		// server's own tick cost, and the alternative was a second control
		// channel for a number this process already has.
		ENGINE_INFO(
			"tick ms p50 {:.3f} · p95 {:.3f} · p99 {:.3f}",
			summary.TickP50Milliseconds,
			summary.TickP95Milliseconds,
			summary.TickP99Milliseconds
		);

		if (Dropped > 0) {
			ENGINE_INFO("server: {} input(s) did not decode as movement", Dropped);
		}

		// **The relay's own counters, and they are separate on purpose.** A
		// client asking too fast, a route nothing could produce and a link that
		// was full are three incidents with three different fixes, and one
		// number for them would bury whichever mattered. Said only when
		// something happened, for the line above's reason.
		if (const ContentRelayStatistics *const relayed = ContentRelayStats();
			relayed != nullptr && relayed->Requests > 0) {
			ENGINE_INFO(
				"server: content relay served {} route(s) in {} bytes · {} refused · {} dropped for rate · "
				"{} client(s) flagged · {} chunk(s) deferred",
				relayed->Served,
				relayed->SentBytes,
				relayed->Refused,
				relayed->Dropped,
				relayed->Flagged,
				relayed->Deferred
			);
		}

		// **Always, and not only when a run asked for the periodic one.** The
		// finding this closes is that the server never read its own counters at
		// all; a report that has to be switched on is a report nobody switches
		// on. It costs one snapshot at the end of a run that is already over,
		// and it says nothing when nothing was counted.
		ReportMetrics("run total");

		if (!Settings.UpdatesReport.empty()) {
			engine::core::DeltaSample updates;
			engine::core::DeltaProfile::Read(updates);
			std::string failure;
			if (engine::core::WriteDeltaReport(Settings.UpdatesReport, updates, "server", "tick", failure)) {
				ENGINE_INFO(
					"updates of {} tick(s) written to '{}'",
					updates.ClosedFrames,
					Settings.UpdatesReport.string()
				);
			} else {
				ENGINE_ERROR("updates report: {}", failure);
				summary.Failed = true;
			}
		}

		if (!Settings.HeapReport.empty()) {
			const engine::core::HeapTotals heap = engine::core::HeapProfile::Totals();
			ENGINE_INFO(
				"heap: {:.1f} MiB live in {} block(s), {:.1f} MiB peak, {} tag(s)",
				static_cast<double>(heap.LiveBytes) / (1024.0 * 1024.0),
				heap.LiveBlocks,
				static_cast<double>(heap.PeakBytes) / (1024.0 * 1024.0),
				heap.Nodes
			);
			if (engine::core::HeapProfile::WriteReport(Settings.HeapReport)) {
				ENGINE_INFO("heap: report written to '{}'", Settings.HeapReport.string());
			} else {
				ENGINE_ERROR("heap: nothing to write to '{}'", Settings.HeapReport.string());
			}
		}

		if (!Settings.ProfilePath.empty()) {
			engine::core::FrameGraph::SetFoldingEnabled(false);
			const size_t folded = engine::core::FrameGraph::FoldedFrames();
			if (engine::core::FrameGraph::WriteFolded(Settings.ProfilePath)) {
				ENGINE_INFO("profile: {} frame(s) folded into {}", folded, Settings.ProfilePath.string());
				if (droppedSpans > 0) {
					ENGINE_WARN(
						"profile: {} scope(s) were dropped, so the capture is incomplete - see "
						"FrameGraph::MAXIMUM_SPANS",
						droppedSpans
					);
				}
			} else {
				ENGINE_ERROR("profile: nothing to write to '{}'", Settings.ProfilePath.string());
			}
		}

		return summary;
	}
}
