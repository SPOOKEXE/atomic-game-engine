#pragma once

// arch-waiver public-header: forward studio API. Collaborative editors use
// this complete team-create contract.

// Team create's session: discovery, invitation, and the ordered edit stream
// shared by the editors in it.
//
// **What this is, exactly.** It is the session layer - an editor announces
// itself on the subnet or registers at a rendezvous point, other editors see
// it, and a `SessionKey` decides who is invited. It is the same
// `network::Presence` the client browses servers with and the origin offers a
// distribution stream with, at `Purpose::Studio` instead of `Game` or
// `Content`, which is the whole reason discovery is a member rather than three
// features.
//
// Discovery only hands over an endpoint. `EditStream` is the shared-document
// half: committed waypoints cross that endpoint in order, remote changes stay
// out of local undo, and model leases serialize edits that overlap. The same
// stream carries the session's chat and its team test: the host runs a real
// game server from the shared place and every editor may join it with a real
// client (see `StartTeamTest`).
//
// @tier client

#include <engine/delivery/Source.hpp>
#include <engine/net/Transport.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <network/Advert.hpp>
#include <network/Directory.hpp>
#include <network/Presence.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <studio/EditStream.hpp>
#include <vector>

namespace studio {

	// What this editor offers when it hosts.
	//
	// @since v0.13
	struct TeamCreateSettings {
		// What to call the session. Empty uses a placeholder.
		std::string Name;

		// The project being edited, shown under the name.
		std::string Project;

		// The secret that makes this session private: 64 hex characters, or a
		// passphrase. Empty invites the whole subnet, which is a choice
		// somebody should make on purpose.
		std::string Secret;

		// A rendezvous point to register with, so editors off this subnet can
		// find it. Empty is LAN only.
		std::string RendezvousAddress;

		// The UDP port the edit stream listens on. Zero binds an ephemeral one,
		// which is what a person hosting from a laptop wants - the announcement
		// carries the port that was bound, so nothing has to be agreed in
		// advance.
		uint16_t Port = 0;

		// How many editors this session will take, or zero for no stated limit.
		uint16_t PeerLimit = 8;
	};

	// A program a team test launched: the host's game server, or an editor's
	// play client.
	//
	// The seam a test replaces, so a session's team test can be exercised
	// without starting a renderer or a server. The real one is a
	// `parallel::Process`.
	class TeamTestChild {
	  public:
		virtual ~TeamTestChild() = default;

		// Whether the program is still running. Also reaps it once it has
		// ended, and kills it once a requested stop has waited too long.
		virtual bool Running() = 0;

		// Asks the program to stop. `Running` turns false once it has, and
		// forces the issue after a short grace period.
		virtual void Stop() = 0;
	};

	// Starts a program for a team test.
	//
	// @return The running child, or null when it could not be started.
	using TeamTestLauncher = std::function<std::unique_ptr<TeamTestChild>(
		const std::filesystem::path &program, const std::vector<std::string> &arguments
	)>;

	// Where the programs a team test runs are.
	struct TeamTestPrograms {
		// The game server the host runs.
		std::filesystem::path Server;

		// The play client every editor that joins runs.
		std::filesystem::path Client;
	};

	// The programs staged beside this one: `<stage>/server/server` and
	// `<stage>/client/client`, the layout every build and release uses.
	TeamTestPrograms StagedTeamTestPrograms();

	// What the host's team test server hands its clients: the host editor's
	// own content sources and the publisher they are signed by. The server
	// relays it over each client's game link, so a guest needs no route to the
	// host's store or origins.
	struct TeamTestContent {
		std::vector<engine::delivery::Source> Sources;
		std::string PublisherKey;
	};

	// The command lines a team test runs, apart from the launching so a test
	// can read them. Both name this process as the parent, so neither program
	// outlives an editor that crashes.
	//@{
	std::vector<std::string> TeamTestServerArguments(
		const std::filesystem::path &place, const TeamTestOffer &offer, const TeamTestContent &content
	);
	std::vector<std::string>
	TeamTestClientArguments(const engine::net::Endpoint &server, const TeamTestOffer &offer);
	//@}

	// Bytes this editor's session socket has carried.
	struct TeamTraffic {
		uint64_t SentBytes = 0;
		uint64_t ReceivedBytes = 0;
	};

	// This editor's presence among the others.
	//
	// One per editor, held by `Editor` and pumped once a frame. Idle until
	// somebody asks it to host or to watch, so an editor that never opens the
	// panel opens no socket.
	//
	// @since v0.13
	class TeamCreate {
	  public:
		// @param log      The command log this editor's edits come from and
		//        arriving edits are applied through.
		// @param universe The worlds those edits touch.
		TeamCreate(CommandLog &log, engine::world::Universe &universe);
		~TeamCreate();

		TeamCreate(const TeamCreate &) = delete;
		TeamCreate &operator=(const TeamCreate &) = delete;

		// Starts announcing this editor, and watching for the others.
		//
		// Replaces whatever was running: hosting twice from one editor would be
		// two sessions somebody has to tell apart, and the second would be the
		// one nobody was invited to.
		//
		// @param settings What to offer.
		// @param[out] error Filled when this returns false, and also when it
		//         returns true but nothing could be announced (see
		//         `Announced`).
		// @param secrets Keys this editor holds for other sessions, so private
		//         sessions it was invited to stay joinable while it hosts.
		// @return `false` when a setting is not usable - a secret that is
		//         neither hex nor words. A subnet that will not carry a
		//         broadcast is not one of those: it is reported through
		//         `Fault` and the rest runs.
		bool Host(
			const TeamCreateSettings &settings, std::string &error, std::span<const std::string> secrets = {}
		);

		// Joins the session a listing names.
		//
		// **The two halves arrive together and that is the point.** Discovery
		// hands over an address; the edit stream is what makes joining mean
		// something. A `Join` that only connected would be a browser.
		//
		// @param at         Where the host is - `network::Listing::Dial`.
		// @param nowSeconds The current time.
		// @param[out] error Filled when this returns false.
		// @param secret     Invitation key for a private session, or empty for public.
		// @return `false` when the address is not one, or no socket could be
		//         opened.
		// @since v0.13
		bool Join(
			const engine::net::Endpoint &at,
			double nowSeconds,
			std::string &error,
			std::string_view secret = {}
		);

		// The edits crossing between this editor and the others.
		//
		// @return The stream, or null when nothing is hosted or joined.
		// @since v0.13
		EditStream *Edits() {
			return Stream.get();
		}

		// Watches for other editors without announcing this one.
		//
		// What somebody opening the panel to look gets, before they have
		// decided to invite anybody.
		//
		// @param rendezvousAddress A point to ask as well as the subnet, or
		//        empty.
		// @param secrets Keys this editor holds, so a private session it was
		//        invited to lists as joinable rather than locked.
		// @return `false` when a secret is not usable.
		bool Watch(const std::string &rendezvousAddress, std::span<const std::string> secrets);

		// Stops announcing and closes every socket.
		//
		// @param nowSeconds The current time.
		void Leave(double nowSeconds);

		// Announces what is due, drains what arrived, and carries edits.
		//
		// @param nowSeconds The current time.
		void Pump(double nowSeconds);

		// Puts one committed waypoint on the wire.
		//
		// What `CommandLog::Watcher::Committed` is wired to. Does nothing when
		// no session is open, which is what keeps an editor that never opens
		// the panel from paying for any of this.
		//
		// @param waypoint   Which waypoint it is, so a refusal can name it.
		// @param commands   One waypoint's worth.
		// @param nowSeconds The current time.
		// @since v0.13
		void PublishEdits(uint64_t waypoint, std::span<const Command> commands, double nowSeconds);

		// Tells the world how many editors are in.
		//
		// @param count The number, including this one.
		void SetCollaborators(uint16_t count);

		// Whether this editor is the host of a running edit session.
		//
		// True even when the announcement failed: guests can still dial the
		// port directly, and the session is this editor's to stop.
		//
		// @return `true` while hosting.
		bool Hosting() const {
			return Stream != nullptr && Stream->Hosting();
		}

		// Whether this editor's session is being announced to the others.
		//
		// @return `true` while hosting and the advert went out.
		bool Announced() const {
			return Announcing;
		}

		// Whether anything is being listened for.
		//
		// @return `true` while hosting or watching.
		bool Watching() const {
			return Presence_ != nullptr;
		}

		// The port the edit stream listens on, which a guest dials.
		//
		// @return The port, or zero when nothing is hosted or joined.
		uint16_t Port() const {
			return Socket != nullptr ? Socket->Local().Port : 0;
		}

		// What this editor announces about itself.
		//
		// @return The advert. Its session id is what somebody is given along
		//         with the key.
		const network::Advert &Session() const {
			return Announcement;
		}

		// The key this session was opened with, as text somebody can pass on.
		//
		// @return The 64 characters, or empty for a public session.
		const std::string &Invitation() const {
			return KeyText;
		}

		// The other editors this one can see.
		//
		// **Includes this editor's own session when a rendezvous point is
		// listing it back**, which is not a bug worth hiding: a host that
		// cannot see its own registration has no way to tell "the point never
		// heard me" from "nobody else is here". `Session()` is what a caller
		// filters by.
		//
		// @return The listings.
		std::span<const network::Listing> Peers() const;

		// What could not be opened.
		//
		// @return The fault, or `None`.
		network::PresenceFault Fault() const;

		// Bytes the session socket has carried since it opened.
		TeamTraffic Traffic() const;

		// --- team test ---------------------------------------------------------
		//
		// **The host runs a real game server from the shared place, and every
		// editor in the session may join it with a real client.** Only the host
		// starts one, because the server runs on the host's machine; a guest
		// asks with `RequestTeamTest`. Stopping it, or the host leaving the
		// session, stops every client: a guest's editor stops its own client
		// the moment it hears the test has ended or loses the session, whether
		// that client had connected or was still connecting.

		// Replaces how programs are started. For tests.
		void SetTeamTestLauncher(TeamTestLauncher launcher) {
			Launch = std::move(launcher);
		}

		// Replaces where the programs are. For tests and unusual layouts.
		void SetTeamTestPrograms(TeamTestPrograms programs) {
			Programs = std::move(programs);
		}

		// Starts a game server on this machine and tells the session.
		//
		// @param place      A saved copy of the place to serve. Owned from
		//        here: it is deleted when the test stops.
		// @param port       The UDP port to serve on, or zero for any free one.
		// @param content    Where the place's assets come from.
		// @param nowSeconds The current time.
		// @param[out] error Filled when this returns false.
		// @return `false` when this editor is not hosting a session, the port
		//         is taken, or the server would not start.
		bool StartTeamTest(
			const std::filesystem::path &place,
			uint16_t port,
			const TeamTestContent &content,
			double nowSeconds,
			std::string &error
		);

		// Stops the host's test: tells the session, then stops the server.
		// Does nothing when no test of this editor's is running.
		void StopTeamTest(double nowSeconds);

		// Launches a play client into the session's running team test.
		//
		// @param[out] error Filled when this returns false.
		// @return `false` when no test is running or the client would not start.
		bool JoinTeamTest(std::string &error);

		// Stops this editor's play client, if it has one.
		void LeaveTeamTest();

		// Asks the host for a team test. Guest only.
		//
		// @param name What to call this editor in the host's panel.
		// @return `false` on a host or when the link would not take it.
		bool RequestTeamTest(std::string_view name, double nowSeconds);

		// The session's team test as this editor knows it.
		TeamTestOffer TeamTest() const {
			return Stream != nullptr ? Stream->TeamTest() : TeamTestOffer{};
		}

		// Whether this editor's play client is running.
		bool PlayingTeamTest() const {
			return Player != nullptr;
		}

		// Whether this editor is serving a team test.
		bool ServingTeamTest() const {
			return Server != nullptr;
		}

		// Why the last team test on this editor ended early or never
		// started, or empty.
		const std::string &TeamTestProblem() const {
			return TestProblem;
		}

	  private:
		bool Open(
			const TeamCreateSettings &settings,
			bool announce,
			std::span<const std::string> secrets,
			std::string &error,
			std::optional<network::SessionKey> key = std::nullopt
		);

		// Moves a starting test to running once its server holds the port,
		// and ends a test whose server has gone. Host only.
		void PumpTeamTest(double nowSeconds);

		// Stops a child and keeps it until it has gone, so nothing is left
		// running and nothing waits on the frame.
		void Retire(std::unique_ptr<TeamTestChild> child);

		// Ends the host's test and records why. Host only.
		void EndTeamTest(double nowSeconds, std::string problem);

		std::unique_ptr<network::Presence> Presence_;

		// The socket the edit stream runs on, and the stream over it.
		//
		// **Its own socket, not the discovery one.** Discovery announces from
		// an ephemeral port and listens on a well-known one; a session is a
		// third thing with a lifetime of its own, and a guest that joined has
		// no reason to stop browsing.
		std::unique_ptr<engine::net::Transport> Socket;
		std::unique_ptr<EditStream> Stream;

		// Where a guest dialled the host, which is also where it reaches the
		// host's test server. Invalid on a host.
		engine::net::Endpoint HostAt;

		// The team test's programs and how they are started.
		TeamTestLauncher Launch;
		TeamTestPrograms Programs;

		// The host's server, the place file it serves, and the offer the
		// session was given. Server is null when this editor serves nothing.
		std::unique_ptr<TeamTestChild> Server;
		std::filesystem::path ServedPlace;
		TeamTestOffer Serving;
		double ServingSince = 0.0;
		double ProbedAt = 0.0;
		uint32_t Generations = 0;

		// This editor's play client, and which test it joined.
		std::unique_ptr<TeamTestChild> Player;
		uint32_t PlayingGeneration = 0;

		// Children asked to stop and not yet gone.
		std::vector<std::unique_ptr<TeamTestChild>> Retiring;

		std::string TestProblem;

		CommandLog *Log = nullptr;
		engine::world::Universe *Worlds = nullptr;
		network::Advert Announcement;
		std::string KeyText;
		bool Announcing = false;
	};
}
