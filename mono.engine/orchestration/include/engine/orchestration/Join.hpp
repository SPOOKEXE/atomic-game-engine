#pragma once

// How a host on another machine becomes one of a driver's hosts.
//
// The host dials, both ends prove they hold the secret (`SealedChannel`), and
// then one message goes each way: the host says what it is, and the driver
// either sends the terms it must run under or says why not. After that the
// channel carries whatever the two agreed to carry, which is
// `world::HostLink`'s protocol and none of this module's business.
//
// **This decides who may talk, never who gets work.** Whether an offer is good
// enough - the version, the content, whether another host is wanted at all - is
// the caller's answer, given through `HostGate::Welcome` or `HostGate::Refuse`.
//
// **Nothing here retries or reconnects.** A host whose connection ends has lost
// its worlds, so what happens next is the supervisor's decision and not a
// socket's.
//
// @tier L12 · server

#include <engine/orchestration/HostSocket.hpp>
#include <engine/orchestration/SealedChannel.hpp>
#include <engine/parallel/Channel.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::orchestration {

	// What a host says about itself when it asks to join.
	//
	// Claims, all of them. The peer holds the secret, and that is the only thing
	// about it that has been checked.
	//
	// @since v0.27
	struct HostOffer {
		// What to call the host in a log, at most `MAXIMUM_NAME` bytes.
		std::string Name;

		// The engine version the host was built as, at most `MAXIMUM_VERSION`
		// bytes.
		std::string Version;

		// Identifies the content the host has loaded, at most `MAXIMUM_DIGEST`
		// bytes.
		std::string ContentDigest;

		// How many worlds the host is willing to run.
		uint32_t Capacity = 1;

		// Whether the host serves its own players, so that one can be sent to
		// the address it joined from.
		bool Listening = false;

		// Longest `Name` either codec accepts.
		static constexpr size_t MAXIMUM_NAME = 128;

		// Longest `Version` either codec accepts.
		static constexpr size_t MAXIMUM_VERSION = 64;

		// Longest `ContentDigest` either codec accepts.
		static constexpr size_t MAXIMUM_DIGEST = 128;
	};

	// The driver's answer, and the terms an accepted host runs under.
	//
	// The rates and the clock are here because every host of one universe has to
	// share them, and a command line on another machine is a second place to set
	// them differently.
	//
	// @since v0.27
	struct HostWelcome {
		// Whether the host is in. Nothing but `Refusal` means anything if not.
		bool Accepted = false;

		// Why not, for a person to read, at most `MAXIMUM_REFUSAL` bytes.
		std::string Refusal;

		// The host's numeric IP as the driver sees it, at most
		// `MAXIMUM_ADDRESS` bytes.
		std::string ObservedAddress;

		// World ticks per second.
		double TickRate = 0.0;

		// Physics steps per second.
		double PhysicsTickRate = 0.0;

		// Replication sends per second.
		double ReplicationTickRate = 0.0;

		// Unix seconds every world's clock is measured from, or negative for
		// the host's own.
		double WallClock = -1.0;

		// Seconds between the checkpoints a host sends back.
		double CheckpointSeconds = 0.0;

		// Whether the driver holds its hosts to one tick at a time.
		bool CoordinateTicks = false;

		// Whether worlds post the traffic a multi-world harness watches.
		bool Chatter = false;

		// Longest `Refusal` either codec accepts.
		static constexpr size_t MAXIMUM_REFUSAL = 512;

		// Longest `ObservedAddress` either codec accepts. An IPv6 address with
		// an interface name after it fits.
		static constexpr size_t MAXIMUM_ADDRESS = 64;
	};

	// Encodes an offer.
	//
	// @return The bytes, or nothing for an offer `DecodeOffer` would refuse.
	std::optional<std::vector<std::byte>> EncodeOffer(const HostOffer &offer);

	// Decodes an offer. Refuses truncation, trailing bytes, another message and
	// a string over its limit.
	//
	// @return The offer, or nothing.
	std::optional<HostOffer> DecodeOffer(std::span<const std::byte> bytes);

	// Encodes a welcome.
	//
	// @return The bytes, or nothing for a welcome `DecodeWelcome` would refuse.
	std::optional<std::vector<std::byte>> EncodeWelcome(const HostWelcome &welcome);

	// Decodes a welcome. Refuses what `DecodeOffer` does, and a number that is
	// not finite.
	//
	// @return The welcome, or nothing.
	std::optional<HostWelcome> DecodeWelcome(std::span<const std::byte> bytes);

	// A host that holds the secret and is waiting for an answer.
	//
	// Destroying it without answering closes the connection, which the host
	// reads as the driver going away.
	//
	// @since v0.27
	struct JoinRequest {
		// The sealed channel, the caller's to keep once the host is welcomed.
		std::unique_ptr<parallel::Channel> Channel;

		// What the host says it is.
		HostOffer Offer;

		// The host's numeric IP with no port.
		std::string Address;
	};

	// The driver's side: a listening port that only lets through peers holding
	// the secret.
	//
	// Pumped from the driver's loop. It never blocks, starts no thread and reads
	// no clock.
	//
	// @since v0.27
	class HostGate {
	  public:
		// The most connections being admitted at once. Further ones wait in the
		// operating system's queue, so a stranger costs a place and no memory.
		static constexpr size_t MAXIMUM_PENDING = 16;

		// How long a connection has to prove itself and send its offer.
		static constexpr double ADMISSION_SECONDS = 5.0;

		// @param listener The port to admit hosts on. With none, nothing ever
		//                 arrives.
		// @param secret   What a host has to hold.
		// @param terms    What an accepted host is told. `Accepted`, `Refusal`
		//                 and `ObservedAddress` are filled per host.
		HostGate(std::unique_ptr<HostListener> listener, const HostSecret &secret, HostWelcome terms);

		// Drops whoever was still being admitted and wipes the secret.
		~HostGate();

		// A listening port has one owner.
		HostGate(const HostGate &) = delete;

		// A listening port has one owner.
		HostGate &operator=(const HostGate &) = delete;

		// Accepts connections, advances every admission and drops the late ones.
		//
		// @param now Seconds on any clock that only moves forward, the same one
		//            every call.
		// @return The hosts whose offers arrived. The caller answers each.
		std::vector<JoinRequest> Pump(double now);

		// Accepts a host and sends it the terms.
		//
		// @param request The host. Its channel stays in it, ready to use.
		// @return Whether the answer was sent. A host that has gone, or terms
		//         that cannot be encoded, answer `false`.
		bool Welcome(JoinRequest &request);

		// Turns a host away and closes its channel.
		//
		// @param request The host. Its channel is gone afterwards.
		// @param reason  For a person to read, cut to
		//                `HostWelcome::MAXIMUM_REFUSAL` bytes.
		void Refuse(JoinRequest &request, std::string reason);

	  private:
		// One connection that has not made its offer yet.
		struct Admission {
			std::unique_ptr<SealedChannel> Channel;
			std::string Address;
			double Deadline = 0.0;
		};

		// Moves one admission along, adding it to `arrived` once its offer is in.
		//
		// @return Whether the admission is over, one way or another.
		bool Advance(Admission &admission, double now, std::vector<JoinRequest> &arrived);

		std::unique_ptr<HostListener> Listener;
		HostSecret Secret{};
		HostWelcome Terms;
		std::vector<Admission> Admissions;
	};

	// A host's connection to the driver that accepted it.
	//
	// @since v0.27
	struct JoinedDriver {
		// The sealed channel to the driver.
		std::unique_ptr<parallel::Channel> Channel;

		// What the driver told this host to run under.
		HostWelcome Terms;

		// The numeric IP that was dialled, with no port.
		std::string DriverAddress;
	};

	// The host's side: dials a driver, proves it holds the secret and waits for
	// an answer.
	//
	// Blocks, sleeping between polls, because a host that has not joined holds
	// no worlds to keep ticking. Never call it from a process that does.
	//
	// @param address        `host:port`, as `DialHost` takes it.
	// @param secret         What the driver was given.
	// @param offer          What to say about this host.
	// @param timeoutSeconds How long the whole join may take.
	// @param[out] error     Why there is no driver, including the reason a
	//                       driver gave for refusing. Untouched on success.
	// @return The driver, or nothing.
	// @since v0.27
	std::optional<JoinedDriver> JoinDriver(
		std::string_view address,
		const HostSecret &secret,
		const HostOffer &offer,
		double timeoutSeconds,
		std::string &error
	);
}
