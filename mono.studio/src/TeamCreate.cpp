#include <engine/assets/Signature.hpp>
#include <engine/core/Clock.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Paths.hpp>
#include <engine/game/Game.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/replication/Listener.hpp>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <ctime>
#include <imgui.h>
#include <optional>
#include <span>
#include <studio/Editor.hpp>
#include <studio/TeamCreate.hpp>
#include <utility>
#include <vector>

namespace studio {

	namespace {
		// The protocol two editors have to agree on to see each other.
		//
		// **Its own number, and not the replication one.** Two builds of the
		// editor that share a wire but differ in what a project *is* should not
		// appear joinable to each other, and the thing that changes when that
		// happens is the editor's release rather than a component encoding.
		//
		// Version 2 batches collaborator views and adds chat and team test.
		constexpr uint32_t STUDIO_PROTOCOL = 2;

		// How long a starting team test server may take to bind its port.
		constexpr double TEAM_TEST_START_SECONDS = 30.0;

		// How often the host checks whether its starting server has bound.
		constexpr double TEAM_TEST_PROBE_SECONDS = 0.25;

		// How long a child asked to stop gets before it is killed.
		constexpr double TEAM_TEST_GRACE_SECONDS = 2.0;

		// The session socket, with every byte through it counted for the panel.
		class CountingTransport final : public engine::net::Transport {
		  public:
			explicit CountingTransport(std::unique_ptr<engine::net::Transport> inner)
				: Inner(std::move(inner)) {}

			engine::net::TransportStatus
			Send(const engine::net::Endpoint &to, std::span<const std::byte> datagram) override {
				const engine::net::TransportStatus status = Inner->Send(to, datagram);
				if (status == engine::net::TransportStatus::Ok) Counted.SentBytes += datagram.size();
				return status;
			}

			Inbound Receive(std::vector<std::byte> &datagram) override {
				const Inbound inbound = Inner->Receive(datagram);
				if (inbound.Status == engine::net::TransportStatus::Ok)
					Counted.ReceivedBytes += datagram.size();
				return inbound;
			}

			engine::net::Endpoint Local() const override {
				return Inner->Local();
			}

			bool Open() const override {
				return Inner->Open();
			}

			void Close() override {
				Inner->Close();
			}

			TeamTraffic Counted;

		  private:
			std::unique_ptr<engine::net::Transport> Inner;
		};

		std::unique_ptr<engine::net::Transport> CountedUdp(uint16_t port) {
			std::unique_ptr<engine::net::Transport> socket = engine::net::MakeUdpTransport(port, {});
			if (socket == nullptr) return nullptr;
			return std::make_unique<CountingTransport>(std::move(socket));
		}

		// A team test program run as a real child process.
		class ProcessChild final : public TeamTestChild {
		  public:
			explicit ProcessChild(engine::parallel::Process process) : Child(std::move(process)) {}

			bool Running() override {
				if (!Child.Poll().Alive()) return false;
				if (StopAsked && std::chrono::steady_clock::now() >= KillAt) {
					Child.Kill();
					return Child.Poll().Alive();
				}
				return true;
			}

			void Stop() override {
				if (StopAsked) return;
				StopAsked = true;
				Child.RequestStop();
				KillAt = std::chrono::steady_clock::now() +
						 std::chrono::duration_cast<std::chrono::steady_clock::duration>(
							 std::chrono::duration<double>(TEAM_TEST_GRACE_SECONDS)
						 );
			}

		  private:
			// Its destructor kills and reaps whatever is still running.
			engine::parallel::Process Child;
			bool StopAsked = false;
			std::chrono::steady_clock::time_point KillAt;
		};

		std::unique_ptr<TeamTestChild>
		LaunchProcess(const std::filesystem::path &program, const std::vector<std::string> &arguments) {
			engine::parallel::Process process;
			if (!process.Start(program, arguments)) return nullptr;
			return std::make_unique<ProcessChild>(std::move(process));
		}

		std::string Hex(std::span<const std::byte> bytes) {
			constexpr std::string_view DIGITS = "0123456789abcdef";
			std::string text;
			text.reserve(bytes.size() * 2);
			for (const std::byte value : bytes) {
				text.push_back(DIGITS[std::to_integer<uint8_t>(value) >> 4]);
				text.push_back(DIGITS[std::to_integer<uint8_t>(value) & 0x0f]);
			}
			return text;
		}

		std::span<const std::byte> Domain(std::string_view text) {
			return {reinterpret_cast<const std::byte *>(text.data()), text.size()};
		}

		// The server's and the client's Ed25519 seeds, both derived from the
		// offer's secret so nothing but the secret crosses the session.
		struct TestIdentities {
			std::array<std::byte, 32> ServerSeed{};
			std::array<std::byte, 32> ClientSeed{};
			std::string ServerPublic;
			std::string ClientPublic;
		};

		std::optional<TestIdentities> IdentitiesOf(const TeamTestOffer &offer) {
			const std::optional<network::SessionKey> key = network::SessionKey::FromSecret(offer.Secret);
			if (!key) return std::nullopt;
			TestIdentities identities;
			identities.ServerSeed = key->Tag(Domain("atomic.studio.teamtest.server.v1"));
			identities.ClientSeed = key->Tag(Domain("atomic.studio.teamtest.client.v1"));
			const std::optional<engine::assets::SigningKey> server =
				engine::assets::SigningKey::FromSeed(identities.ServerSeed);
			const std::optional<engine::assets::SigningKey> client =
				engine::assets::SigningKey::FromSeed(identities.ClientSeed);
			if (!server || !client) return std::nullopt;
			identities.ServerPublic = server->Public().ToHex();
			identities.ClientPublic = client->Public().ToHex();
			return identities;
		}

		// Hex when it is exactly that, words otherwise - `cdn::Stream` makes
		// the same choice for the same reason.
		std::optional<network::SessionKey> ReadSecret(std::string_view secret) {
			if (secret.empty()) {
				return std::nullopt;
			}
			std::optional<network::SessionKey> key = network::SessionKey::FromText(secret);
			if (!key) {
				key = network::SessionKey::FromPassphrase(secret);
			}
			return key;
		}
	}

	TeamTestPrograms StagedTeamTestPrograms() {
		const std::filesystem::path stage = engine::core::Paths::Base().parent_path();
		return {
			stage / "server" / engine::core::Paths::Program("server"),
			stage / "client" / engine::core::Paths::Program("client"),
		};
	}

	std::vector<std::string> TeamTestServerArguments(
		const std::filesystem::path &place, const TeamTestOffer &offer, const TeamTestContent &content
	) {
		const std::optional<TestIdentities> identities = IdentitiesOf(offer);
		if (!identities) return {};
		// Never idle-closed, because the world has to be there when the
		// first collaborator arrives. Mock DataStores, because a test must not
		// write somebody's live data.
		std::vector<std::string> arguments{
			"--game",
			place.string(),
			"--listen",
			std::to_string(offer.Port),
			"--identity-key",
			Hex(identities->ServerSeed),
			"--admit-key",
			identities->ClientPublic,
			"--idle-close",
			"never",
			"--datastore-environment",
			"mock",
			"--parent-pid",
			std::to_string(engine::parallel::CurrentProcessId()),
		};
		// **Relayed, the server's default content mode**, so assets reach a
		// guest over the link it already has. Directories are made absolute
		// because the server does not share this editor's working directory.
		for (const engine::delivery::Source &source : content.Sources) {
			if (!source.Enabled || !source.Readable()) continue;
			std::string entry;
			if (source.Kind == engine::delivery::SourceKind::Directory) {
				std::error_code ignored;
				entry = "dir:" + std::filesystem::absolute(source.Location, ignored).string();
			} else if (source.Kind == engine::delivery::SourceKind::Http) {
				entry = source.Location;
			} else {
				continue;
			}
			arguments.push_back("--flag");
			arguments.push_back("server.content-sources=" + entry);
		}
		if (!content.PublisherKey.empty()) {
			arguments.push_back("--flag");
			arguments.push_back("server.content-publisher-key=" + content.PublisherKey);
		}
		return arguments;
	}

	std::vector<std::string>
	TeamTestClientArguments(const engine::net::Endpoint &server, const TeamTestOffer &offer) {
		const std::optional<TestIdentities> identities = IdentitiesOf(offer);
		if (!identities) return {};
		// No redial: when the test ends the client is stopped, and one that
		// redialled a server that has gone would look like a hang.
		std::vector<std::string> arguments{
			"--connect",
			server.Text(),
			"--server-key",
			identities->ServerPublic,
			"--play-key",
			Hex(identities->ClientSeed),
			"--reconnect-attempts",
			"0",
			"--parent-pid",
			std::to_string(engine::parallel::CurrentProcessId()),
		};
		// **Pinned rather than taken from the server**, so the client trusts the
		// same publisher the host's editor does and nothing a relay could name.
		if (std::any_of(offer.Publisher.begin(), offer.Publisher.end(), [](std::byte value) {
				return value != std::byte{0};
			})) {
			arguments.push_back("--publisher-key");
			arguments.push_back(Hex(offer.Publisher));
		}
		return arguments;
	}

	TeamCreate::TeamCreate(CommandLog &log, engine::world::Universe &universe)
		: Launch(LaunchProcess), Programs(StagedTeamTestPrograms()), Log(&log), Worlds(&universe) {}

	TeamCreate::~TeamCreate() {
		// Every child is stopped here, so closing the editor leaves no server
		// or client behind. Destroying a process handle kills what is left.
		StopTeamTest(engine::core::Clock::Seconds());
		LeaveTeamTest();
	}

	bool TeamCreate::Host(
		const TeamCreateSettings &settings, std::string &error, std::span<const std::string> secrets
	) {
		std::optional<network::SessionKey> key;
		if (!settings.Secret.empty()) {
			key = ReadSecret(settings.Secret);
			if (!key) {
				error = "the session key is neither 64 hex characters nor a passphrase";
				return false;
			}
		}

		// The stream first, because the port it binds is the port the
		// announcement has to carry - `settings.Port` of zero binds an
		// ephemeral one, and an advert naming zero sends every guest nowhere.
		std::unique_ptr<engine::net::Transport> nextSocket = CountedUdp(settings.Port);
		if (nextSocket == nullptr) {
			error = "could not open a socket to host the session on";
			return false;
		}
		std::unique_ptr<EditStream> nextStream =
			EditStream::Host(*nextSocket, *Log, *Worlds, settings.PeerLimit, key ? &*key : nullptr);
		if (nextStream == nullptr) {
			error = "could not derive the private session identity";
			return false;
		}

		TeamCreateSettings offering = settings;
		offering.Port = nextSocket->Local().Port;

		if (!Open(offering, true, secrets, error, std::move(key))) {
			return false;
		}

		// The stream borrows its transport, so replacement follows destruction
		// order as deliberately as Leave does. A test belongs to the session it
		// was offered in, so it ends with it.
		StopTeamTest(engine::core::Clock::Seconds());
		LeaveTeamTest();
		Stream.reset();
		Socket.reset();
		Socket = std::move(nextSocket);
		Stream = std::move(nextStream);
		HostAt = {};
		return true;
	}

	bool TeamCreate::Join(
		const engine::net::Endpoint &at, double nowSeconds, std::string &error, std::string_view secret
	) {
		if (!at.IsValid()) {
			error = "that session has no address to join";
			return false;
		}

		// An ephemeral port: a guest is dialling out, and a well-known one
		// would be a port a second editor on the same machine could not take.
		std::unique_ptr<engine::net::Transport> nextSocket = CountedUdp(0);
		if (nextSocket == nullptr) {
			error = "could not open a socket to join from";
			return false;
		}

		std::optional<network::SessionKey> key;
		if (!secret.empty()) {
			key = ReadSecret(secret);
			if (!key) {
				error = "the session key is neither 64 hex characters nor a passphrase";
				return false;
			}
		}

		std::unique_ptr<EditStream> nextStream =
			EditStream::Join(*nextSocket, at, nowSeconds, *Log, *Worlds, key ? &*key : nullptr);
		if (nextStream == nullptr) {
			error = "could not derive the private session identity";
			return false;
		}
		StopTeamTest(nowSeconds);
		LeaveTeamTest();
		Stream.reset();
		Socket.reset();
		Socket = std::move(nextSocket);
		Stream = std::move(nextStream);
		HostAt = at;
		return true;
	}

	void TeamCreate::PublishEdits(uint64_t waypoint, std::span<const Command> commands, double nowSeconds) {
		if (Stream != nullptr) {
			Stream->Publish(waypoint, commands, nowSeconds);
		}
	}

	bool TeamCreate::Watch(const std::string &rendezvousAddress, std::span<const std::string> secrets) {
		// Checked before anything is replaced, so a mistyped key leaves the
		// current presence running instead of swapping it for one that cannot
		// see the session the key was for.
		for (const std::string &secret : secrets) {
			if (!ReadSecret(secret)) {
				return false;
			}
		}

		TeamCreateSettings watching;
		watching.RendezvousAddress = rendezvousAddress;

		std::string ignored;
		const bool opened = Open(watching, false, secrets, ignored);
		if (!opened) {
			ENGINE_WARN("team create: {}", ignored);
		}
		return opened;
	}

	bool TeamCreate::Open(
		const TeamCreateSettings &settings,
		bool announce,
		std::span<const std::string> secrets,
		std::string &error,
		std::optional<network::SessionKey> key
	) {
		if (announce && !key && !settings.Secret.empty()) {
			key = ReadSecret(settings.Secret);
			if (!key) {
				error = "the session key is neither 64 hex characters nor a passphrase";
				return false;
			}
		}

		network::Advert advert;
		if (announce) {
			advert.Session = network::SessionId::Draw();
			if (!advert.Session.IsValid()) {
				error = "no entropy for a session id, so this editor cannot be announced";
				return false;
			}
			advert.Use = network::Purpose::Studio;
			advert.Admits = key ? network::Access::Private : network::Access::Public;
			advert.Protocol = STUDIO_PROTOCOL;
			// **The default, said rather than assumed.** A team-create host is a
			// `replication::Listener` on its settings' default wire, which is
			// QUIC as of v0.19, so this is that value repeated where a peer can
			// read it before dialling.
			advert.Transports = engine::replication::ListenerSettings{}.Wire;
			// The wildcard with the port a peer would connect to, exactly as a
			// game server announces: the listing at the other end resolves the
			// address against where the datagram came from.
			advert.At = engine::net::Endpoint::FromIPv4({0, 0, 0, 0}, settings.Port);
			advert.Name = settings.Name.empty() ? std::string("atomic studio") : settings.Name;
			advert.Detail = settings.Project;
			advert.Peers = 1;
			advert.PeerLimit = settings.PeerLimit;
		}

		network::PresenceSettings presence;
		presence.Announce = announce;
		// An editor always watches. Hosting without seeing the others is an
		// editor that cannot tell whether anybody accepted.
		presence.Discover = true;
		presence.RendezvousAddress = settings.RendezvousAddress;
		presence.Protocol = STUDIO_PROTOCOL;
		presence.Use = network::Purpose::Studio;

		// Kept before the key is moved into the presence, because this is what
		// somebody copies out of the panel and sends to the people they are
		// inviting.
		KeyText = key ? key->Text() : std::string();

		Presence_ = network::Presence::Open(presence, advert, std::move(key));
		Announcement = Presence_->Advertised();
		Announcing = announce && Presence_->Announcing();

		for (const std::string &secret : secrets) {
			std::optional<network::SessionKey> held = ReadSecret(secret);
			if (held) {
				Presence_->Seen().Trust(std::move(*held));
			} else {
				// Named rather than dropped: a key that was meant to unlock a
				// session and did not is the reason somebody cannot see it.
				ENGINE_WARN("team create: a held key is neither 64 hex characters nor a passphrase");
			}
		}

		if (announce && !Announcing) {
			error = "nothing could be announced - see the fault";
			// Not a failure to open. The rendezvous half may still be running,
			// and an editor that refused to watch because it could not
			// broadcast would be refusing over the wrong half.
		}
		return true;
	}

	void TeamCreate::Leave(double nowSeconds) {
		// **The test first, while the stream can still say it has ended**, so
		// every guest stops its client now rather than when its link times out.
		StopTeamTest(nowSeconds);
		LeaveTeamTest();
		// One last pump puts the stop on the wire. A millisecond on, because a
		// link sends nothing more in a tick it has already advanced through,
		// and `Leave` is often called in the same frame as `Pump`.
		if (Stream != nullptr && Stream->Hosting()) Stream->Pump(nowSeconds + 0.001);

		// The stream before the socket it borrows. A stream outliving its
		// transport is a dangling reference in a destructor, which is the least
		// debuggable place for one.
		Stream.reset();
		Socket.reset();
		HostAt = {};

		if (Presence_ != nullptr) {
			Presence_->Withdraw(nowSeconds);
			Presence_.reset();
		}
		Announcing = false;
		Announcement = {};
		KeyText.clear();
	}

	void TeamCreate::Pump(double nowSeconds) {
		if (Presence_ != nullptr) {
			Presence_->Pump(nowSeconds);
		}
		if (Stream != nullptr) {
			Stream->Pump(nowSeconds);
			if (Announcing) {
				SetCollaborators(static_cast<uint16_t>(Stream->Editors()));
			}
		}
		PumpTeamTest(nowSeconds);
	}

	TeamTraffic TeamCreate::Traffic() const {
		const auto *counted = dynamic_cast<const CountingTransport *>(Socket.get());
		return counted != nullptr ? counted->Counted : TeamTraffic{};
	}

	bool TeamCreate::StartTeamTest(
		const std::filesystem::path &place,
		uint16_t port,
		const TeamTestContent &content,
		double nowSeconds,
		std::string &error
	) {
		std::error_code ignored;
		const auto refuse = [&](std::string why) {
			std::filesystem::remove(place, ignored);
			error = std::move(why);
			return false;
		};
		if (!Hosting()) return refuse("only the session's host can start a team test");
		if (Server != nullptr) return refuse("a team test is already running");

		// **The port is checked by taking it**, and an ephemeral one is chosen
		// the same way: the server is told a number, so a zero would leave the
		// session with nothing to dial.
		{
			std::unique_ptr<engine::net::Transport> probe = engine::net::MakeUdpTransport(port, {});
			if (probe == nullptr) return refuse("port " + std::to_string(port) + " is already in use");
			port = probe->Local().Port;
		}

		const std::optional<network::SessionKey> drawn = network::SessionKey::Draw();
		if (!drawn) return refuse("no entropy for a team test secret");
		TeamTestOffer offer;
		offer.State = TeamTestState::Starting;
		offer.Port = port;
		offer.Generation = ++Generations;
		offer.Secret = drawn->Tag(Domain("atomic.studio.teamtest.secret.v1"));
		if (const std::optional<engine::assets::PublicKey> publisher =
				engine::assets::PublicKey::FromHex(content.PublisherKey)) {
			std::memcpy(offer.Publisher.data(), publisher->Value.data(), offer.Publisher.size());
		}

		const std::vector<std::string> arguments = TeamTestServerArguments(place, offer, content);
		if (arguments.empty()) return refuse("could not derive the team test identities");
		std::unique_ptr<TeamTestChild> server = Launch(Programs.Server, arguments);
		if (server == nullptr)
			return refuse("could not start the game server at " + Programs.Server.string());

		Server = std::move(server);
		ServedPlace = place;
		Serving = offer;
		ServingSince = nowSeconds;
		ProbedAt = nowSeconds;
		TestProblem.clear();
		Stream->OfferTeamTest(Serving, nowSeconds);
		Stream->ClearTeamTestRequests();
		return true;
	}

	void TeamCreate::StopTeamTest(double nowSeconds) {
		if (Server == nullptr) return;
		EndTeamTest(nowSeconds, {});
	}

	void TeamCreate::EndTeamTest(double nowSeconds, std::string problem) {
		// The session hears first, so every client stops while the server is
		// still going down rather than after it has vanished from under them.
		if (Stream != nullptr && Stream->Hosting()) {
			TeamTestOffer stopped;
			stopped.Generation = Serving.Generation;
			Stream->OfferTeamTest(stopped, nowSeconds);
		}
		Retire(std::move(Server));
		LeaveTeamTest();
		std::error_code ignored;
		if (!ServedPlace.empty()) std::filesystem::remove(ServedPlace, ignored);
		ServedPlace.clear();
		Serving = {};
		TestProblem = std::move(problem);
		if (!TestProblem.empty()) ENGINE_WARN("team test: {}", TestProblem);
	}

	bool TeamCreate::JoinTeamTest(std::string &error) {
		const TeamTestOffer offer = TeamTest();
		if (offer.State != TeamTestState::Running) {
			error = "no team test is running";
			return false;
		}
		if (Player != nullptr && PlayingGeneration == offer.Generation) {
			error = "already in this team test";
			return false;
		}
		// The host plays on its own machine; a guest reaches the server where
		// it reached the session.
		engine::net::Endpoint server = HostAt.IsValid() ? HostAt : engine::net::Endpoint::LoopbackIPv4(0);
		server.Port = offer.Port;
		const std::vector<std::string> arguments = TeamTestClientArguments(server, offer);
		if (arguments.empty()) {
			error = "could not derive the team test identities";
			return false;
		}
		std::unique_ptr<TeamTestChild> player = Launch(Programs.Client, arguments);
		if (player == nullptr) {
			error = "could not start the client at " + Programs.Client.string();
			return false;
		}
		LeaveTeamTest();
		Player = std::move(player);
		PlayingGeneration = offer.Generation;
		return true;
	}

	void TeamCreate::LeaveTeamTest() {
		Retire(std::move(Player));
		PlayingGeneration = 0;
	}

	bool TeamCreate::RequestTeamTest(std::string_view name, double nowSeconds) {
		return Stream != nullptr && Stream->RequestTeamTest(name, nowSeconds);
	}

	void TeamCreate::Retire(std::unique_ptr<TeamTestChild> child) {
		if (child == nullptr) return;
		child->Stop();
		Retiring.push_back(std::move(child));
	}

	void TeamCreate::PumpTeamTest(double nowSeconds) {
		std::erase_if(Retiring, [](const std::unique_ptr<TeamTestChild> &child) {
			return !child->Running();
		});

		if (Server != nullptr) {
			if (Stream == nullptr || !Stream->Hosting()) {
				EndTeamTest(nowSeconds, {});
			} else if (!Server->Running()) {
				EndTeamTest(nowSeconds, "the game server stopped; see its log in the output");
			} else if (Serving.State == TeamTestState::Starting &&
					   nowSeconds - ProbedAt >= TEAM_TEST_PROBE_SECONDS) {
				ProbedAt = nowSeconds;
				// **Ready is "the port is taken".** The server binds its port
				// once the place is loaded, and a bind that now fails here is
				// the one signal that needs no protocol with the server.
				if (engine::net::MakeUdpTransport(Serving.Port, {}) == nullptr) {
					Serving.State = TeamTestState::Running;
					Stream->OfferTeamTest(Serving, nowSeconds);
				} else if (nowSeconds - ServingSince >= TEAM_TEST_START_SECONDS) {
					EndTeamTest(nowSeconds, "the game server did not start listening in time");
				}
			}
		}

		if (Player != nullptr) {
			// **A client is only as alive as the test it joined.** Stopped,
			// replaced, or no longer heard of because the session went: in every
			// case it is stopped now, whether it was connected or still dialling.
			const TeamTestOffer offer = TeamTest();
			const bool current =
				offer.State == TeamTestState::Running && offer.Generation == PlayingGeneration;
			if (!current || !Player->Running()) LeaveTeamTest();
		}
	}

	void TeamCreate::SetCollaborators(uint16_t count) {
		if (Presence_ == nullptr || !Announcing || count == Announcement.Peers) {
			return;
		}
		Announcement.Peers = count;
		Presence_->SetAdvert(Announcement);
	}

	std::span<const network::Listing> TeamCreate::Peers() const {
		if (Presence_ == nullptr) {
			return {};
		}
		return Presence_->Seen().Listings();
	}

	network::PresenceFault TeamCreate::Fault() const {
		return Presence_ == nullptr ? network::PresenceFault::None : Presence_->Fault();
	}

	// --- the menu and panel --------------------------------------------------

	void Editor::WatchForTeam() {
		if (Team == nullptr) {
			TeamStatus = "team create is not initialised";
			return;
		}

		std::vector<std::string> keys;
		if (TeamKeyField[0] != '\0') {
			keys.emplace_back(TeamKeyField);
		}
		if (Team->Watch(TeamPointField, keys)) {
			TeamStatus = keys.empty() ? "looking for public sessions" : "looking for invited sessions";
		} else {
			TeamStatus = "the invitation key could not be used";
		}
	}

	void Editor::HostTeam() {
		if (Team == nullptr) {
			TeamStatus = "team create is not initialised";
			return;
		}
		if (TeamPrivateField && TeamKeyField[0] == '\0') {
			TeamStatus = "a private session needs an invitation key or passphrase";
			return;
		}

		TeamCreateSettings offering;
		offering.Name = TeamNameField;
		offering.Project = GamePath.empty() ? std::string() : GamePath.stem().string();
		offering.Secret = TeamPrivateField ? std::string(TeamKeyField) : std::string();
		offering.RendezvousAddress = TeamPointField;
		offering.Port = static_cast<uint16_t>(std::clamp(TeamPortField, 0, 65535));
		offering.PeerLimit = static_cast<uint16_t>(std::clamp(TeamPeerLimitField, 0, 65535));

		std::vector<std::string> keys;
		if (TeamKeyField[0] != '\0') {
			keys.emplace_back(TeamKeyField);
		}

		std::string trouble;
		if (!Team->Host(offering, trouble, keys)) {
			TeamStatus = trouble;
			Say("team create: " + trouble, engine::core::LogLevel::Error);
			return;
		}

		// The advert carries the wildcard address, which nobody can dial, so
		// the port is what is worth showing.
		const std::string port = std::to_string(Team->Port());
		if (Team->Announced()) {
			TeamStatus = "hosting on port " + port;
		} else {
			// Still hosting: a guest given the address and port can join.
			// Only discovery is missing, and the fault line says why.
			TeamStatus = "hosting on port " + port + ", but not announced";
			Say("team create: " + trouble, engine::core::LogLevel::Warning);
		}
	}

	void Editor::JoinTeam(const engine::net::Endpoint &address, bool privateSession) {
		if (Team == nullptr) {
			TeamStatus = "team create is not initialised";
			return;
		}
		if (Team->Hosting()) {
			TeamStatus = "stop hosting before joining another session";
			return;
		}
		if (privateSession && TeamKeyField[0] == '\0') {
			TeamStatus = "a private session needs its invitation key";
			return;
		}

		std::string trouble;
		if (!Team->Join(
				address,
				engine::core::Clock::Seconds(),
				trouble,
				privateSession ? std::string_view(TeamKeyField) : std::string_view()
			)) {
			TeamStatus = trouble;
			Say("team create: " + trouble, engine::core::LogLevel::Error);
			return;
		}
		TeamStatus = "connecting to " + address.Text();
	}

	void Editor::LeaveTeam() {
		if (Team == nullptr) {
			return;
		}
		Team->Leave(engine::core::Clock::Seconds());
		TeamStatus = "left team create";
	}

	void Editor::StartTeamTest() {
		if (Team == nullptr || !Team->Hosting()) {
			TeamStatus = "only the session's host can start a team test";
			return;
		}
		// The server serves the authored place, so a running scene would hand
		// collaborators whatever its scripts had done to it.
		if (AnyRunning()) {
			TeamStatus = "stop the running scenes before starting a team test";
			return;
		}
		if (!FlushExportBuffers()) {
			TeamStatus = "could not save the open scripts for the team test";
			return;
		}

		std::error_code failed;
		const std::filesystem::path directory = std::filesystem::temp_directory_path(failed);
		if (failed) {
			TeamStatus = "no temporary directory to save the team test place in";
			return;
		}
		const std::filesystem::path place =
			directory / ("atomic-team-test-" + Team->Session().Session.Text().substr(0, 12) +
						 std::string(engine::game::GAME_EXTENSION));
		std::string trouble;
		if (!engine::game::SaveGame(*Universe, GameName, RenderingProfiles, place, trouble)) {
			TeamStatus = "could not save the place for the team test: " + trouble;
			return;
		}
		const uint16_t port = static_cast<uint16_t>(std::clamp(TeamTestPortField, 0, 65535));
		// The server relays what this editor itself reads from, under the
		// publisher this editor trusts.
		const engine::delivery::DeliverySettings delivery = Content.ToSettings();
		TeamTestContent content;
		content.Sources = delivery.Sources;
		if (!delivery.Publisher.IsZero()) content.PublisherKey = delivery.Publisher.ToHex();
		if (!Team->StartTeamTest(place, port, content, engine::core::Clock::Seconds(), trouble)) {
			TeamStatus = trouble;
			Say("team test: " + trouble, engine::core::LogLevel::Error);
			return;
		}
		TeamStatus = "team test starting on port " + std::to_string(Team->TeamTest().Port);
	}

	void Editor::StopTeamTest() {
		if (Team == nullptr) return;
		Team->StopTeamTest(engine::core::Clock::Seconds());
		TeamStatus = "team test stopped";
	}

	void Editor::JoinTeamTest() {
		if (Team == nullptr) return;
		std::string trouble;
		if (!Team->JoinTeamTest(trouble)) {
			TeamStatus = trouble;
			Say("team test: " + trouble, engine::core::LogLevel::Error);
			return;
		}
		TeamStatus = "joined the team test";
	}

	void Editor::RequestTeamTest() {
		if (Team == nullptr) return;
		const char *name = TeamNameField[0] == '\0' ? "Studio" : TeamNameField;
		TeamStatus = Team->RequestTeamTest(name, engine::core::Clock::Seconds())
						 ? "asked the host for a team test"
						 : "could not reach the host";
	}

	void Editor::NoticeTeamTest() {
		if (Team == nullptr) return;
		const TeamTestOffer offer = Team->TeamTest();
		const auto state = static_cast<uint8_t>(offer.State);
		if (state == TeamTestNoticedState && offer.Generation == TeamTestNoticedGeneration) return;
		const bool wasRunning = TeamTestNoticedState == static_cast<uint8_t>(TeamTestState::Running);
		TeamTestNoticedState = state;
		TeamTestNoticedGeneration = offer.Generation;
		if (offer.State == TeamTestState::Running && !Team->Hosting()) {
			Say("team test: the host started a team test. Join it from the Team Create menu.");
		} else if (offer.State == TeamTestState::Stopped && wasRunning) {
			Say("team test: the team test has ended");
		}
		if (!Team->TeamTestProblem().empty() && offer.State == TeamTestState::Stopped)
			Say("team test: " + Team->TeamTestProblem(), engine::core::LogLevel::Warning);
	}

	void Editor::DrawTeamTest() {
		const EditStream *stream = Team->Edits();
		if (stream == nullptr) return;
		const TeamTestOffer offer = Team->TeamTest();

		ImGui::SeparatorText("Team Test");
		switch (offer.State) {
		case TeamTestState::Stopped:
			ImGui::TextDisabled("Not running.");
			break;
		case TeamTestState::Starting:
			ImGui::TextUnformatted("Starting the game server...");
			break;
		case TeamTestState::Running:
			ImGui::Text("Running on port %u", offer.Port);
			break;
		}
		if (!Team->TeamTestProblem().empty())
			ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.35f, 1.0f), "%s", Team->TeamTestProblem().c_str());

		if (Team->Hosting()) {
			if (!Team->ServingTeamTest()) {
				ImGui::SetNextItemWidth(120.0f);
				if (ImGui::InputInt("Test port", &TeamTestPortField, 0, 0))
					TeamTestPortField = std::clamp(TeamTestPortField, 0, 65535);
				if (ImGui::IsItemHovered()) ImGui::SetTooltip("0 chooses an available port automatically");
				if (ImGui::Button("Start team test")) StartTeamTest();
			} else if (ImGui::Button("Stop team test")) {
				StopTeamTest();
			}
			for (const EditStream::TestRequest &request : stream->TeamTestRequests())
				ImGui::Text(
					"%s asked for a team test", request.Name.empty() ? "an editor" : request.Name.c_str()
				);
			if (!stream->TeamTestRequests().empty() && ImGui::SmallButton("Dismiss requests"))
				Team->Edits()->ClearTeamTestRequests();
		} else if (offer.State == TeamTestState::Stopped) {
			ImGui::BeginDisabled(!stream->Connected());
			if (ImGui::Button("Ask host for a team test")) RequestTeamTest();
			ImGui::EndDisabled();
		}

		if (offer.State == TeamTestState::Running) {
			if (Team->PlayingTeamTest()) {
				ImGui::SameLine();
				if (ImGui::Button("Leave team test")) Team->LeaveTeamTest();
			} else {
				ImGui::SameLine();
				if (ImGui::Button("Join team test")) JoinTeamTest();
			}
		}
	}

	void Editor::DrawTeamChat() {
		if (!ShowTeamChat) return;
		if (!ImGui::Begin("Team Chat", &ShowTeamChat)) {
			ImGui::End();
			return;
		}
		EditStream *stream = Team != nullptr ? Team->Edits() : nullptr;
		if (stream == nullptr) {
			ImGui::TextDisabled("Host or join a Team Create session to chat.");
			ImGui::End();
			return;
		}

		const float footer = ImGui::GetFrameHeightWithSpacing();
		if (ImGui::BeginChild("lines", ImVec2(0.0f, -footer))) {
			for (const ChatLine &line : stream->Chat()) {
				const std::time_t sent = static_cast<std::time_t>(line.SentAtUnixSeconds);
				char clock[8] = "--:--";
				if (const std::tm *local = std::localtime(&sent))
					std::strftime(clock, sizeof(clock), "%H:%M", local);
				ImGui::TextDisabled("%s", clock);
				ImGui::SameLine();
				const bool mine = line.Author == stream->Self();
				ImGui::TextColored(
					mine ? ImVec4(0.55f, 0.8f, 1.0f, 1.0f) : ImVec4(1.0f, 0.85f, 0.45f, 1.0f),
					"%s",
					line.Name.empty() ? "editor" : line.Name.c_str()
				);
				ImGui::SameLine();
				ImGui::TextWrapped("%s", line.Text.c_str());
			}
			// Follow new lines, unless somebody has scrolled up to read.
			if (stream->ChatCount() != TeamChatSeen && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4.0f)
				ImGui::SetScrollHereY(1.0f);
		}
		ImGui::EndChild();
		TeamChatSeen = stream->ChatCount();

		if (TeamChatRefocus) {
			ImGui::SetKeyboardFocusHere();
			TeamChatRefocus = false;
		}
		ImGui::SetNextItemWidth(-1.0f);
		if (ImGui::InputTextWithHint(
				"##chat",
				"message",
				TeamChatField,
				sizeof(TeamChatField),
				ImGuiInputTextFlags_EnterReturnsTrue
			)) {
			const char *name = TeamNameField[0] == '\0' ? "Studio" : TeamNameField;
			if (stream->SendChat(
					name,
					TeamChatField,
					static_cast<uint64_t>(std::time(nullptr)),
					engine::core::Clock::Seconds()
				))
				TeamChatField[0] = '\0';
			TeamChatRefocus = true;
		}
		ImGui::End();
	}

	void Editor::DrawTeamCreateMenu() {
		ImGui::MenuItem("Team Create Panel", nullptr, &ShowTeamCreate);
		ImGui::Separator();

		if (Team == nullptr) {
			ImGui::TextDisabled("Not initialised");
			return;
		}

		if (!Team->Watching()) {
			if (ImGui::MenuItem("Look for Editors")) {
				WatchForTeam();
			}
		} else {
			ImGui::TextDisabled(
				"%zu session%s found", Team->Peers().size(), Team->Peers().size() == 1 ? "" : "s"
			);
		}

		const bool joined = Team->Edits() != nullptr && !Team->Hosting();
		ImGui::BeginDisabled(joined);
		if (ImGui::MenuItem(Team->Hosting() ? "Stop Hosting" : "Host Session", nullptr, Team->Hosting())) {
			if (Team->Hosting()) {
				LeaveTeam();
			} else {
				HostTeam();
			}
		}
		ImGui::EndDisabled();

		if (!Team->Hosting() && (Team->Watching() || Team->Edits() != nullptr)) {
			if (ImGui::MenuItem(joined ? "Leave Session" : "Stop Looking")) {
				LeaveTeam();
			}
		}

		if (const EditStream *stream = Team->Edits()) {
			ImGui::Separator();
			const uint64_t unread = stream->ChatCount() - std::min(stream->ChatCount(), TeamChatSeen);
			const std::string chat = unread == 0 || ShowTeamChat
										 ? std::string("Team Chat")
										 : "Team Chat (" + std::to_string(unread) + ")";
			ImGui::MenuItem(chat.c_str(), nullptr, &ShowTeamChat);

			const TeamTestOffer offer = Team->TeamTest();
			if (Team->Hosting()) {
				if (ImGui::MenuItem(Team->ServingTeamTest() ? "Stop Team Test" : "Start Team Test")) {
					if (Team->ServingTeamTest())
						StopTeamTest();
					else
						StartTeamTest();
				}
			} else if (offer.State == TeamTestState::Stopped) {
				ImGui::BeginDisabled(!stream->Connected());
				if (ImGui::MenuItem("Ask Host for Team Test")) RequestTeamTest();
				ImGui::EndDisabled();
			}
			if (offer.State == TeamTestState::Running) {
				if (Team->PlayingTeamTest()) {
					if (ImGui::MenuItem("Leave Team Test")) Team->LeaveTeamTest();
				} else if (ImGui::MenuItem("Join Team Test")) {
					JoinTeamTest();
				}
			}
		}
	}

	void Editor::DrawTeamCreate() {
		if (!ShowTeamCreate) {
			return;
		}
		if (!ImGui::Begin("Team Create", &ShowTeamCreate)) {
			ImGui::End();
			return;
		}
		if (Team == nullptr) {
			ImGui::TextDisabled("Team create is not initialised.");
			ImGui::End();
			return;
		}

		if (!Team->Watching()) {
			ImGui::TextUnformatted("Not looking for anybody yet.");
			ImGui::Spacing();
			if (ImGui::Button("Look for editors")) {
				WatchForTeam();
			}
		} else {
			if (Team->Hosting()) {
				ImGui::Text("Hosting \"%s\"", Team->Session().Name.c_str());
				ImGui::TextUnformatted(Team->Session().Session.Text().c_str());
				if (ImGui::SmallButton("Copy session id")) {
					ImGui::SetClipboardText(Team->Session().Session.Text().c_str());
				}
				if (!Team->Invitation().empty()) {
					ImGui::SameLine();
					// The key is the invitation. It has to be copyable or a
					// private session is a session of one - `SessionKey::Text`
					// carries that argument in full.
					if (ImGui::SmallButton("Copy key")) {
						ImGui::SetClipboardText(Team->Invitation().c_str());
					}
				}
			} else {
				ImGui::TextUnformatted("Watching. Nothing is being announced about this editor.");
			}

			if (Team->Fault() != network::PresenceFault::None) {
				ImGui::TextColored(
					ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "discovery: %s", network::Describe(Team->Fault())
				);
			}
		}

		ImGui::Separator();

		ImGui::InputTextWithHint("Name", "what to call this session", TeamNameField, sizeof(TeamNameField));
		ImGui::Checkbox("Private session", &TeamPrivateField);
		ImGui::SameLine();
		ImGui::Checkbox("Show key", &TeamRevealKey);
		ImGui::InputTextWithHint(
			"Invitation key",
			"passphrase or 64 hex characters",
			TeamKeyField,
			sizeof(TeamKeyField),
			TeamRevealKey ? ImGuiInputTextFlags_None : ImGuiInputTextFlags_Password
		);
		ImGui::TextDisabled("The key also unlocks private sessions you discover.");
		ImGui::InputTextWithHint(
			"Rendezvous", "host:port, for editors off this subnet", TeamPointField, sizeof(TeamPointField)
		);

		ImGui::SetNextItemWidth(120.0f);
		if (ImGui::InputInt("Listen port", &TeamPortField, 0, 0)) {
			TeamPortField = std::clamp(TeamPortField, 0, 65535);
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("0 chooses an available port automatically");
		}
		ImGui::SetNextItemWidth(120.0f);
		if (ImGui::InputInt("Editor limit", &TeamPeerLimitField, 1, 4)) {
			TeamPeerLimitField = std::clamp(TeamPeerLimitField, 0, 65535);
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("0 allows any number of editors");
		}

		const bool joined = Team->Edits() != nullptr && !Team->Hosting();
		ImGui::BeginDisabled(joined);
		if (ImGui::Button(Team->Hosting() ? "Stop hosting" : "Host session")) {
			if (Team->Hosting()) {
				LeaveTeam();
			} else {
				HostTeam();
			}
		}
		ImGui::EndDisabled();
		if (!Team->Hosting() && (Team->Watching() || Team->Edits() != nullptr)) {
			ImGui::SameLine();
			if (ImGui::Button(joined ? "Leave session" : "Stop looking")) {
				LeaveTeam();
			}
		}

		if (!TeamStatus.empty()) {
			ImGui::TextDisabled("%s", TeamStatus.c_str());
		}

		ImGui::InputTextWithHint("Join address", "127.0.0.1:47600", TeamJoinField, sizeof(TeamJoinField));
		ImGui::Checkbox("Private address", &TeamJoinPrivateField);
		const std::optional<engine::net::Endpoint> manual = engine::net::Endpoint::Parse(TeamJoinField);
		ImGui::BeginDisabled(!manual.has_value() || Team->Hosting());
		if (ImGui::Button("Join address") && manual) {
			JoinTeam(*manual, TeamJoinPrivateField);
		}
		ImGui::EndDisabled();

		ImGui::Separator();

		const std::span<const network::Listing> peers = Team->Peers();
		if (peers.empty()) {
			ImGui::TextDisabled("No other editors seen.");
		} else if (ImGui::BeginTable(
					   "editors", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp
				   )) {
			ImGui::TableSetupColumn("Editor");
			ImGui::TableSetupColumn("Project");
			ImGui::TableSetupColumn("Found");
			ImGui::TableSetupColumn("Editors");
			ImGui::TableSetupColumn("Action");
			ImGui::TableHeadersRow();

			for (const network::Listing &row : peers) {
				if (row.Session.Session == Team->Session().Session) {
					// This editor, listed back by the rendezvous point. Useful
					// to know and not useful to look at.
					continue;
				}
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.Session.Name.c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.Session.Detail.c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(network::Describe(row.Via));
				ImGui::TableNextColumn();
				if (row.Session.PeerLimit == 0) {
					ImGui::Text("%u", row.Session.Peers);
				} else {
					ImGui::Text("%u/%u", row.Session.Peers, row.Session.PeerLimit);
				}
				ImGui::TableNextColumn();
				const std::string rowId = row.Session.Session.Text();
				if (row.Joinable() && row.Dial().IsValid()) {
					ImGui::BeginDisabled(Team->Hosting());
					if (ImGui::SmallButton(("Join##" + rowId).c_str())) {
						JoinTeam(row.Dial(), row.Session.Admits == network::Access::Private);
					}
					ImGui::EndDisabled();
				} else if (row.Session.IsFull()) {
					ImGui::TextDisabled("full");
				} else if (row.Session.Admits == network::Access::Private) {
					if (TeamKeyField[0] == '\0') {
						ImGui::TextDisabled("key required");
					} else {
						// Watching again replaces the presence, which would
						// stop this editor's own announcement. A host already
						// trusts the key it was started with.
						ImGui::BeginDisabled(Team->Hosting());
						if (ImGui::SmallButton(("Unlock##" + rowId).c_str())) {
							WatchForTeam();
						}
						ImGui::EndDisabled();
					}
				} else {
					ImGui::TextDisabled("no address");
				}
			}
			ImGui::EndTable();
		}

		ImGui::Separator();

		if (const EditStream *stream = Team->Edits()) {
			const EditCounters &edits = stream->Counters();

			// **Who is where, which is the half a lock is actually for.** The
			// refusal is the mechanism; seeing that somebody is working on a
			// model *before* you try is what stops the refusal happening.
			const std::span<const Lease> held = stream->Locks().Held();
			if (!held.empty() && ImGui::BeginTable("holds", 2, ImGuiTableFlags_RowBg)) {
				ImGui::TableSetupColumn("Editing");
				ImGui::TableSetupColumn("Who");
				ImGui::TableHeadersRow();

				for (const Lease &lease : held) {
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(Describe(lease.Subject).c_str());
					ImGui::TableNextColumn();
					if (lease.Holder == stream->Self()) {
						ImGui::TextUnformatted("you");
					} else {
						ImGui::Text("editor %u", lease.Holder);
					}
				}
				ImGui::EndTable();
			}

			const std::span<const studio::Waiting> queue = stream->Locks().Queue();
			if (!queue.empty()) {
				ImGui::TextDisabled("%zu waiting behind them", queue.size());
			}

			ImGui::Text(
				"%s · %zu editor%s",
				stream->Connected() ? "connected" : "connecting",
				stream->Editors(),
				stream->Editors() == 1 ? "" : "s"
			);
			ImGui::TextDisabled(
				"sent %llu · received %llu · applied %llu",
				static_cast<unsigned long long>(edits.Sent),
				static_cast<unsigned long long>(edits.Received),
				static_cast<unsigned long long>(edits.Applied)
			);
			const TeamTraffic traffic = Team->Traffic();
			ImGui::TextDisabled(
				"socket out %.1f KB · in %.1f KB",
				static_cast<double>(traffic.SentBytes) / 1024.0,
				static_cast<double>(traffic.ReceivedBytes) / 1024.0
			);
			if (stream->Backlog() > 0) {
				// **Waiting is not failing**, and a person watching a
				// colleague's screen not change wants to know which. An edit
				// held back has already happened here; what is waiting is the
				// message.
				ImGui::TextDisabled("%zu edit(s) waiting for a turn", stream->Backlog());
			}
			if (edits.Undelivered > 0 || edits.Malformed > 0) {
				// **Both are worth seeing and they are different problems.**
				// Undelivered is this end's link refusing; malformed is the
				// other end sending something this build cannot read.
				ImGui::TextColored(
					ImVec4(0.95f, 0.45f, 0.35f, 1.0f),
					"undelivered %llu · malformed %llu",
					static_cast<unsigned long long>(edits.Undelivered),
					static_cast<unsigned long long>(edits.Malformed)
				);
			}
			DrawTeamTest();
			if (ImGui::SmallButton("Open chat")) ShowTeamChat = true;
		} else {
			ImGui::TextDisabled("Host or join to share edits.");
		}

		ImGui::TextDisabled(
			"Edits, undo and redo replicate. Ctrl+Z reverses what you did,\n"
			"never what somebody else did. Two people on one model take turns -\n"
			"whoever asked first goes first, and nobody's work is lost."
		);

		ImGui::End();
	}
}
