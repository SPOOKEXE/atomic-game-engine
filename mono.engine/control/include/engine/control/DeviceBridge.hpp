#pragma once

// The door for a program outside the engine that feeds virtual devices.
//
// A hand tracker, a button box or a test connects to `127.0.0.1`, shows the token the
// host wrote to a file, and sends samples as JSON lines. `script::ReadDeviceFeedLine`
// reads them and `script::FeedDevice` queues them, so a sample from here meets the same
// limits, the same `PreprocessData` and the same tick as one a script pushed.
//
// Closed unless somebody asks for it by a flag. All socket work happens in `Poll` on
// the caller's thread, and nothing there waits. A producer that sends faster than the
// world takes is not read any further, so the socket pushes back on it.
//
// @tier L13 · shared

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace engine::ecs {
	class Store;
}

namespace engine::world {
	class Universe;
	struct WorldId;
}

namespace engine::control {
	// The port tools assume. Not used unless a flag names it.
	inline constexpr uint16_t DEFAULT_DEVICE_BRIDGE_PORT = 8740;
	// Programs connected at once.
	inline constexpr size_t MAX_DEVICE_BRIDGE_CLIENTS = 4;
	// Samples and ends one connection may have read and not delivered.
	inline constexpr size_t MAX_DEVICE_BRIDGE_WAITING = 64;
	// Seconds a connection has for its hello.
	inline constexpr double DEVICE_BRIDGE_HELLO_SECONDS = 5.0;

	// How a host opens the bridge.
	struct DeviceBridgeOptions {
		// TCP port on loopback. Zero lets the system choose, readable from `Port`.
		uint16_t Port = DEFAULT_DEVICE_BRIDGE_PORT;
		// Where the token is. A file that has one keeps it. Otherwise the bridge writes a
		// new one that only this user may read, and removes it when it closes. Empty
		// means `DefaultDeviceTokenPath`.
		std::filesystem::path TokenFile;
	};

	// Counters for a panel or a tool.
	struct DeviceBridgeStatistics {
		// Programs that are connected and said a good hello.
		size_t Connected = 0;
		// Samples a device's queue took.
		uint64_t Accepted = 0;
		// Samples refused by the queue or for want of a device.
		uint64_t Refused = 0;
		// Lines that were no message, connections with a bad hello included.
		uint64_t Malformed = 0;
	};

	// Where the token goes when nobody says: a folder of this user that others cannot
	// read, named after the port. Empty when the system has no such folder.
	std::filesystem::path DefaultDeviceTokenPath(uint16_t port);

	// A loopback listener for device producers.
	//
	// @since v0.28
	class DeviceBridge final {
	  public:
		DeviceBridge();
		~DeviceBridge();
		DeviceBridge(const DeviceBridge &) = delete;
		DeviceBridge &operator=(const DeviceBridge &) = delete;

		// Opens the port.
		//
		// @param failure Set to words when the answer is false.
		bool Start(const DeviceBridgeOptions &options, std::string &failure);

		// Closes every connection and the port, and removes a token the bridge made.
		// The devices are told by the next `Deliver`, or go stale on their own.
		void Stop();

		// Whether the port is open.
		bool Running() const;
		// The port in use.
		uint16_t Port() const;
		// The file the token is in.
		const std::filesystem::path &TokenFile() const;

		// Reads and writes what is ready. Call it once per frame.
		//
		// @param now The host's clock, in seconds.
		void Poll(double now);

		// Queues what arrived for the devices of a world, and disconnects those whose
		// producer has gone. Call it before the world ticks.
		void Deliver(ecs::Store &store);

		// Disconnects everything the bridge fed in a world that is no longer played.
		void Leave(ecs::Store &store);

		// A host's whole share of a frame: `Poll`, then `Deliver` to the world that is
		// played. A world that is played no longer is left first.
		//
		// @param played The world, or an invalid id for none. Samples wait until there is one.
		void Serve(world::Universe &universe, world::WorldId played, double now);

		// What has happened so far.
		DeviceBridgeStatistics Statistics() const;

	  private:
		struct Impl;
		std::unique_ptr<Impl> State;
	};
}
