// A sixteen-editor team create session, measured.
//
// A host and fifteen guests on an in-memory routed network, every datagram
// counted. The session joins, every editor makes an edit, everybody idles
// with a moving camera and then a still one, chat and a team test go round,
// and the numbers that say whether this holds up at
// sixteen are printed: join time, edit propagation, bytes per participant and
// the time each pump costs. The checks are budgets with headroom, so a change
// that makes fan-out quadratic again fails here rather than in a crowded
// session.

#include <engine/ecs/Store.hpp>
#include <engine/net/Transport.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <span>
#include <string>
#include <studio/Commands.hpp>
#include <studio/EditStream.hpp>
#include <vector>

TEST_SUITE_ID("studio.teamcreate.scale")
TEST_DEPENDS("studio.editstream")

using engine::ecs::Entity;
using engine::ecs::Store;
using engine::net::Endpoint;
using engine::net::Transport;
using engine::net::TransportStatus;
using studio::Command;
using studio::CommandLog;
using studio::EditStream;

namespace {
	// One end of the routed loopback, with every byte through it counted.
	class CountingTransport final : public Transport {
	  public:
		explicit CountingTransport(std::unique_ptr<Transport> inner) : Inner(std::move(inner)) {}

		TransportStatus Send(const Endpoint &to, std::span<const std::byte> datagram) override {
			const TransportStatus status = Inner->Send(to, datagram);
			if (status == TransportStatus::Ok) {
				SentBytes += datagram.size();
				SentDatagrams++;
			}
			return status;
		}

		Inbound Receive(std::vector<std::byte> &datagram) override {
			const Inbound inbound = Inner->Receive(datagram);
			if (inbound.Status == TransportStatus::Ok) {
				ReceivedBytes += datagram.size();
				ReceivedDatagrams++;
			}
			return inbound;
		}

		Endpoint Local() const override {
			return Inner->Local();
		}

		bool Open() const override {
			return Inner->Open();
		}

		void Close() override {
			Inner->Close();
		}

		uint64_t SentBytes = 0;
		uint64_t ReceivedBytes = 0;
		uint64_t SentDatagrams = 0;
		uint64_t ReceivedDatagrams = 0;

	  private:
		std::unique_ptr<Transport> Inner;
	};

	// One editor: its document, its log and its end of the session.
	struct Participant {
		engine::world::Universe Worlds;
		engine::world::WorldId Scene;
		CommandLog Log;
		std::unique_ptr<CountingTransport> Wire;
		std::unique_ptr<EditStream> Stream;
		CommandLog::Watcher Watcher;
		double PumpSeconds = 0.0;
		uint64_t Pumps = 0;

		Participant() : Log(Worlds) {
			engine::world::WorldSettings settings;
			settings.Name = engine::core::Name("Scene");
			Scene = Worlds.Create(settings);
			Worlds.Enter(Scene, [](Store &store) { engine::scene::InstallServices(store); });
		}

		size_t Parts() {
			size_t count = 0;
			Worlds.Enter(Scene, [&](Store &store) {
				store.EachChild(engine::scene::WorkspaceOf(store), [&](Entity child) {
					if (store.InstanceNameOf(child).Text().starts_with("Part")) count++;
				});
			});
			return count;
		}

		void Insert(const std::string &name) {
			Worlds.Enter(Scene, [&](Store &store) {
				const Entity part = store.CreateInstance(engine::scene::PartClass(), name);
				store.SetParent(part, engine::scene::WorkspaceOf(store));
				Log.RecordCreate(store, Scene, part, "Insert " + name);
			});
		}
	};

	struct Fixture {
		Fixture() {
			engine::parallel::Jobs::Start(1);
			engine::scene::RegisterSceneComponents();
			engine::scene::RegisterSceneClasses();
		}
		~Fixture() {
			engine::parallel::Jobs::Stop();
		}
		Fixture(const Fixture &) = delete;
		Fixture &operator=(const Fixture &) = delete;
	};

	uint64_t Traffic(const Participant &participant) {
		return participant.Wire->SentBytes + participant.Wire->ReceivedBytes;
	}
}

TEST_CASE("sixteen editors join, edit and idle within budget", "[studio][teamcreate][scale]") {
	Fixture fixture;
	constexpr size_t EDITORS = 16;
	constexpr double TICK = 1.0 / 60.0;

	std::vector<std::unique_ptr<Transport>> ends = engine::net::MakeLoopbackTransport(EDITORS);
	REQUIRE(ends.size() == EDITORS);
	std::vector<std::unique_ptr<Participant>> editors;
	for (size_t index = 0; index < EDITORS; ++index) {
		editors.push_back(std::make_unique<Participant>());
		editors.back()->Wire = std::make_unique<CountingTransport>(std::move(ends[index]));
	}
	Participant &host = *editors.front();

	double now = 0.0;
	host.Stream = EditStream::Host(*host.Wire, host.Log, host.Worlds, EDITORS);
	REQUIRE(host.Stream != nullptr);
	for (size_t index = 1; index < EDITORS; ++index) {
		Participant &guest = *editors[index];
		guest.Stream = EditStream::Join(*guest.Wire, host.Wire->Local(), now, guest.Log, guest.Worlds);
		REQUIRE(guest.Stream != nullptr);
	}
	for (auto &editor : editors) {
		Participant *self = editor.get();
		self->Watcher.Committed = [self, &now](uint64_t waypoint, std::span<const Command> group) {
			self->Stream->Publish(waypoint, group, now);
		};
		self->Log.Watch(self->Watcher);
	}

	const auto pump = [&] {
		now += TICK;
		for (auto &editor : editors) {
			const auto started = std::chrono::steady_clock::now();
			editor->Stream->Pump(now);
			editor->PumpSeconds +=
				std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
			editor->Pumps++;
		}
	};
	const auto resetCost = [&] {
		for (auto &editor : editors) {
			editor->PumpSeconds = 0.0;
			editor->Pumps = 0;
		}
	};
	const auto averageGuestMicros = [&] {
		double seconds = 0.0;
		uint64_t pumps = 0;
		for (size_t index = 1; index < EDITORS; ++index) {
			seconds += editors[index]->PumpSeconds;
			pumps += editors[index]->Pumps;
		}
		return pumps == 0 ? 0.0 : seconds * 1e6 / static_cast<double>(pumps);
	};
	const auto hostMicros = [&] {
		return host.Pumps == 0 ? 0.0 : host.PumpSeconds * 1e6 / static_cast<double>(host.Pumps);
	};

	// Join: every guest admitted and greeted, and the host counting all of them.
	const auto joinStarted = std::chrono::steady_clock::now();
	const auto admitted = [&] {
		if (host.Stream->Editors() != EDITORS) return false;
		for (size_t index = 1; index < EDITORS; ++index)
			if (!editors[index]->Stream->Connected()) return false;
		return true;
	};
	int joinTicks = 0;
	for (; joinTicks < 2048 && !admitted(); ++joinTicks)
		pump();
	const double joinMillis =
		std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - joinStarted).count();
	REQUIRE(admitted());
	const double joinHostMicros = hostMicros();

	// Edit propagation: one editor at a time inserts a part, and the clock runs
	// until every other editor has it.
	resetCost();
	std::vector<uint64_t> before(EDITORS);
	for (size_t index = 0; index < EDITORS; ++index)
		before[index] = Traffic(*editors[index]);
	int worstTicks = 0;
	int totalTicks = 0;
	for (size_t author = 0; author < EDITORS; ++author) {
		editors[author]->Insert("Part" + std::to_string(author));
		const auto arrived = [&] {
			for (auto &editor : editors)
				if (editor->Parts() != author + 1) return false;
			return true;
		};
		int ticks = 0;
		for (; ticks < 512 && !arrived(); ++ticks)
			pump();
		CAPTURE(author);
		REQUIRE(arrived());
		worstTicks = std::max(worstTicks, ticks);
		totalTicks += ticks;
	}
	const double editHostMicros = hostMicros();
	const double editGuestMicros = averageGuestMicros();

	// Idle with presence: every editor's camera moves every tenth of a second
	// for five seconds, which is what a session looks like most of the time.
	resetCost();
	for (size_t index = 0; index < EDITORS; ++index)
		before[index] = Traffic(*editors[index]);
	constexpr int IDLE_TICKS = 300;
	for (int tick = 0; tick < IDLE_TICKS; ++tick) {
		if (tick % 6 == 0) {
			for (size_t index = 0; index < EDITORS; ++index) {
				studio::RemotePresence presence;
				presence.DisplayName = "editor " + std::to_string(index);
				presence.World = "Scene";
				presence.Position = {static_cast<float>(tick), 0.0f, static_cast<float>(index)};
				presence.Selection = {"Workspace", "Part" + std::to_string(index)};
				editors[index]->Stream->PublishPresence(presence, now);
			}
		}
		pump();
	}
	const double idleSeconds = IDLE_TICKS * TICK;
	const double hostIdleRate = static_cast<double>(Traffic(host) - before[0]) / idleSeconds;
	double guestIdleRate = 0.0;
	for (size_t index = 1; index < EDITORS; ++index)
		guestIdleRate += static_cast<double>(Traffic(*editors[index]) - before[index]) / idleSeconds;
	guestIdleRate /= static_cast<double>(EDITORS - 1);
	for (size_t index = 1; index < EDITORS; ++index)
		CHECK(editors[index]->Stream->RemotePresences().size() == EDITORS - 1);

	const double movingHostMicros = hostMicros();
	const double movingGuestMicros = averageGuestMicros();

	// Idle and still: every editor offers the same view ten times a second,
	// which is what the editor does when nobody touches the mouse.
	resetCost();
	for (size_t index = 0; index < EDITORS; ++index)
		before[index] = Traffic(*editors[index]);
	const uint64_t guestDatagramsBefore =
		editors[1]->Wire->SentDatagrams + editors[1]->Wire->ReceivedDatagrams;
	for (int tick = 0; tick < IDLE_TICKS; ++tick) {
		if (tick % 6 == 0) {
			for (size_t index = 0; index < EDITORS; ++index) {
				studio::RemotePresence presence;
				presence.DisplayName = "editor " + std::to_string(index);
				presence.World = "Scene";
				presence.Selection = {"Workspace", "Part" + std::to_string(index)};
				editors[index]->Stream->PublishPresence(presence, now);
			}
		}
		pump();
	}
	const double hostStillRate = static_cast<double>(Traffic(host) - before[0]) / idleSeconds;
	double guestStillRate = 0.0;
	for (size_t index = 1; index < EDITORS; ++index)
		guestStillRate += static_cast<double>(Traffic(*editors[index]) - before[index]) / idleSeconds;
	guestStillRate /= static_cast<double>(EDITORS - 1);
	const double guestStillDatagrams =
		static_cast<double>(
			editors[1]->Wire->SentDatagrams + editors[1]->Wire->ReceivedDatagrams - guestDatagramsBefore
		) /
		idleSeconds;

	// Chat: every editor says one line, and the clock runs until all sixteen
	// lines are with everybody.
	for (size_t index = 0; index < EDITORS; ++index)
		REQUIRE(editors[index]->Stream->SendChat("editor", "line " + std::to_string(index), 0, now));
	const auto chatted = [&] {
		for (auto &editor : editors)
			if (editor->Stream->Chat().size() != EDITORS) return false;
		return true;
	};
	int chatTicks = 0;
	for (; chatTicks < 512 && !chatted(); ++chatTicks)
		pump();
	REQUIRE(chatted());

	// Team test: the host offers a running test and then stops it; every
	// guest has to hear both.
	studio::TeamTestOffer offer;
	offer.State = studio::TeamTestState::Running;
	offer.Port = 47000;
	offer.Generation = 1;
	host.Stream->OfferTeamTest(offer, now);
	const auto heard = [&](studio::TeamTestState state) {
		for (size_t index = 1; index < EDITORS; ++index)
			if (editors[index]->Stream->TeamTest().State != state) return false;
		return true;
	};
	int offerTicks = 0;
	for (; offerTicks < 512 && !heard(studio::TeamTestState::Running); ++offerTicks)
		pump();
	REQUIRE(heard(studio::TeamTestState::Running));
	offer.State = studio::TeamTestState::Stopped;
	host.Stream->OfferTeamTest(offer, now);
	int stopTicks = 0;
	for (; stopTicks < 512 && !heard(studio::TeamTestState::Stopped); ++stopTicks)
		pump();
	REQUIRE(heard(studio::TeamTestState::Stopped));

	std::printf(
		"team create x%zu: chat to all %d ticks; team test start heard in %d ticks, stop in %d ticks; "
		"idle still host %.1f KB/s, guest %.1f KB/s (%.0f datagrams/s)\n",
		EDITORS,
		chatTicks,
		offerTicks,
		stopTicks,
		hostStillRate / 1024.0,
		guestStillRate / 1024.0,
		guestStillDatagrams
	);

	std::printf(
		"team create x%zu: join %d ticks (%.1f ms wall, host pump %.1f us); edit propagation avg %.1f "
		"ticks, worst %d ticks; edit pumps host %.1f us, guest %.1f us; idle with presence host %.1f "
		"KB/s, guest %.1f KB/s, pumps host %.1f us, guest %.1f us\n",
		EDITORS,
		joinTicks,
		joinMillis,
		joinHostMicros,
		static_cast<double>(totalTicks) / static_cast<double>(EDITORS),
		worstTicks,
		editHostMicros,
		editGuestMicros,
		hostIdleRate / 1024.0,
		guestIdleRate / 1024.0,
		movingHostMicros,
		movingGuestMicros
	);

	// Budgets with headroom over what was measured, so a regression to
	// per-editor relays or per-frame resends fails here.
	CHECK(worstTicks <= 30);
	CHECK(chatTicks <= 30);
	CHECK(offerTicks <= 30);
	CHECK(stopTicks <= 30);
	// Measured at about 70 and 3 KB/s on the host. A still session costs
	// only the once-a-second acknowledgement that keeps each link alive.
	CHECK(hostIdleRate < 120.0 * 1024.0);
	CHECK(hostStillRate < 16.0 * 1024.0);
}
