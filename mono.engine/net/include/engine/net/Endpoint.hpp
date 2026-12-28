#pragma once

// Where a datagram came from, and where one is going.
//
// This is the transport's half of an address and nothing more. It is a value:
// copyable, comparable, and carrying no handle to anything. A
// `Transport` hands one back with every datagram it receives, and takes one with
// every datagram it sends.
//
// **It names no vendor type, and that is the whole reason it exists.** asio is
// `VENDOR` in this module rather than `VENDOR_PUBLIC`, so a public header here
// may not name a socket, an `io_context`, an `error_code` or an asio endpoint -
// `net/AGENTS.md` states it and the build cannot check it. Passing an
// `asio::ip::udp::endpoint` across this boundary would put asio's headers in
// every module that links `net` and would pin the transport to one library
// permanently.
//
// **Sixteen bytes and a family, so IPv6 is not a later migration.** A four-byte
// address would fit today's tests and would have to be widened by every caller
// the day a v6 socket appears. The address is stored big-endian - the order the
// numbering in `127.0.0.1` reads in, and the order every wire format and every
// socket API already uses - so a conversion is a copy rather than a byte swap
// somebody forgets on one side.
//
// **A `Connection` is not an `Endpoint`.** An address is where bytes go; a
// `ConnectionId` is who is on the other end and whether they are still there.
// Two peers behind one NAT share an address, and one peer that reconnects from a
// new port keeps its identity - so the transport routes by this and the
// lifecycle above it keys by that.
//
// @tier L11 · shared

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace engine::net {

	// Which kind of address an Endpoint holds, and therefore how many of its
	// bytes mean anything.
	//
	// @since v0.3
	enum class AddressFamily : uint8_t {
		// No address at all. What a default-constructed Endpoint carries, so a
		// partly filled record does not read as "somewhere valid".
		None,

		// Four address bytes, in the first four. The rest are zero.
		IPv4,

		// All sixteen address bytes.
		IPv6,
	};

	// One peer's address and port, as a value with no socket behind it.
	//
	// @since v0.3
	struct Endpoint {
		// The address, big-endian, zero-padded past the family's width.
		//
		// Big-endian rather than host order because that is what every socket
		// API and every wire format already holds, so both conversions are a
		// copy. A host-order field would be byte-swapped on one side and, on a
		// little-endian machine, would look correct anyway until somebody built
		// for a big-endian one.
		std::array<std::byte, 16> Address{};

		// The port, in host order. Nothing writes it to a wire, so there is
		// nothing for it to be the wrong way round for.
		uint16_t Port = 0;

		// Which of Address's bytes are part of the address.
		AddressFamily Family = AddressFamily::None;

		// Whether this names somewhere.
		//
		// Says the value was filled in, not that anything is listening there -
		// on an unreliable transport nothing can answer the second question
		// without sending something and waiting.
		//
		// @return `true` unless the family is `None`.
		bool IsValid() const {
			return Family != AddressFamily::None;
		}

		// Whether this address is reachable from the public internet, so dialling
		// it discloses nothing about the machine or network doing the dialling.
		//
		// **For an address somebody else chose.** A game server or a package
		// that names an endpoint picks where this machine connects from inside
		// its own network, so loopback, private, link-local (cloud metadata),
		// carrier NAT, multicast and reserved ranges all answer false. A v6 form
		// that carries a v4 address is judged by the v4 address it reaches.
		//
		// Nothing in this module resolves a name, so the endpoint tested is the
		// endpoint dialled and there is no second lookup to rebind.
		//
		// @return `true` only for a globally routable unicast address.
		// @since v0.28
		bool IsPublic() const;

		// Whether two endpoints name the same address and port.
		bool operator==(const Endpoint &other) const = default;

		// Ordering, so an endpoint can key a sorted container without a caller
		// inventing a comparator that disagrees with somebody else's.
		auto operator<=>(const Endpoint &other) const = default;

		// Renders as `127.0.0.1:7777`, or `[::1]:7777` for a v6 address.
		//
		// The brackets are not decoration: without them the colons of a v6
		// address and the colon before the port are the same character, and
		// every log line becomes ambiguous. Parse reads back what this writes.
		//
		// @return The text, or `none` for an invalid endpoint.
		std::string Text() const;

		// Builds an endpoint from four big-endian address bytes.
		//
		// @param address The address, in the order it is written in.
		// @param port The port, in host order.
		// @return The endpoint.
		static Endpoint FromIPv4(const std::array<uint8_t, 4> &address, uint16_t port);

		// Builds an endpoint from sixteen big-endian address bytes.
		//
		// @param address The address, in the order it is written in.
		// @param port The port, in host order.
		// @return The endpoint.
		static Endpoint FromIPv6(const std::array<uint8_t, 16> &address, uint16_t port);

		// The IPv4 loopback address, 127.0.0.1, on `port`.
		//
		// @param port The port, in host order.
		// @return The endpoint.
		static Endpoint LoopbackIPv4(uint16_t port);

		// The limited broadcast address, 255.255.255.255, on `port`.
		//
		// **The limited one rather than a subnet-directed one, deliberately.**
		// A subnet broadcast - 192.168.1.255 - has to be computed from an
		// interface's address and netmask, which means enumerating interfaces
		// and picking one, and a machine with a VPN or a container bridge has
		// several that all look plausible. The limited address needs none of
		// that: the kernel puts it out of the interface the route table
		// chooses, every host on that link receives it, and no router forwards
		// it. That is exactly the reach LAN discovery wants.
		//
		// A socket may only send here with `TransportSettings::Broadcast` set;
		// without it the send is refused by the operating system rather than
		// silently delivered to nobody.
		//
		// @param port The port, in host order.
		// @return The endpoint.
		// @since v0.13
		static Endpoint BroadcastIPv4(uint16_t port);

		// Every address this machine can be reached on, one per interface
		// address, with port zero: the address part of where a listener is
		// reachable, to be paired with the port it bound.
		//
		// Loopback is included. A server on this machine is a server on the
		// local network too, and this list is what a startup banner prints so a
		// player knows what to type into a client. Multicast and unspecified
		// addresses are not listed - nobody dials them - and an address held
		// on two interfaces is listed once. Empty when the operating system
		// declines to say.
		//
		// @return The addresses, in the order the operating system reported them.
		// @since v0.29
		static std::vector<Endpoint> LocalAddresses();

		// Parses what Text produced, refusing anything else.
		//
		// **The text is hostile.** It arrives from a command line, a
		// configuration file or a server list, so a missing port, a port over
		// 65535, an unbracketed v6 address and trailing rubbish are each
		// refused rather than half-read into a partly filled endpoint. A host
		// *name* is refused too: resolving one is a blocking call to a network
		// service, and nothing at this layer may block.
		//
		// @param text An address and port, as `127.0.0.1:7777` or `[::1]:7777`.
		// @return The endpoint, or nothing when the text is not one.
		static std::optional<Endpoint> Parse(std::string_view text);
	};
}
