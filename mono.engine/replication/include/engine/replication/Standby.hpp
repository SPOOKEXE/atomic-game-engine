#pragma once

// A second connection to the same world, held ready.
//
// A client whose player is about to be served by another host opens one of these
// beside the connection it plays on. It is admitted, it says who it is, and it is
// sent no world: the greeting tells that host to wait. When the player has moved, the
// caller takes the connection out and polls it into the store it already has. The
// first snapshot is then applied over what is there, so an instance both hosts sent is
// the same instance.
//
// @tier L12 · shared

#include <engine/ecs/Store.hpp>
#include <engine/net/Transport.hpp>
#include <engine/replication/Connector.hpp>

#include <cstddef>
#include <memory>
#include <span>
#include <vector>

namespace engine::replication {

	// A second connection, to a host the player may cross to, that fills its own store
	// until the client is ready to change to it.
	class Standby {
	  public:
		// The wire is declared first, as the connection borrows it.
		struct Opened {
			std::unique_ptr<net::Transport> Wire;
			std::unique_ptr<Connector> Link;
		};

		// @param wire     A socket of its own.
		// @param greeting Said once admitted, and again every `repeat` seconds, so the
		//                 far side knows somebody is still waiting.
		Standby(
			std::unique_ptr<net::Transport> wire,
			const net::Endpoint &server,
			double nowSeconds,
			const ConnectorSettings &settings,
			std::vector<std::byte> greeting,
			double repeat
		);

		// @param world The store the caller plays in, from when it claims its player on.
		//              The first of the new world can come with the answer.
		void Pump(double nowSeconds, ecs::Store *world = nullptr);

		// Whether it was admitted and has said so, and nothing has gone wrong since.
		bool Ready() const {
			return Greeted && !Failed();
		}

		// Whether it is of no use any more: refused, lost, or sent a world before there was
		// one to put it in.
		bool Failed() const;

		bool Send(std::span<const std::byte> message, double nowSeconds) {
			return Held.Link->SendUser(message, nowSeconds);
		}

		// The user messages that came since the last call, in order.
		std::vector<std::vector<std::byte>> Take();

		// For changing the simulated network in front of it.
		net::Transport *Wire() const {
			return Held.Wire.get();
		}

		// Gives the connection up. What is left here can only be destroyed.
		Opened Release();

	  private:
		Opened Held;
		// Where the connector writes, though nothing should come before it is taken.
		ecs::Store Nothing;
		std::vector<std::byte> Greeting;
		double Repeat = 0.0;
		double GreetAt = 0.0;
		bool Greeted = false;
		bool Early = false;
		std::vector<std::vector<std::byte>> Heard;
	};
}
