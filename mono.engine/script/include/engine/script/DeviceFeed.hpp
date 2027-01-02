#pragma once

// What a program outside the engine says to feed a virtual device, and how it gets in.
//
// One JSON object per line. The program says hello with the host's token, then sends
// samples for named sources. A device takes them when its creator named that source in
// `ExternalSource`. This file reads the lines and queues the samples. It owns no
// socket: that is `control::DeviceBridge`, and a test gives it text.
//
// Nothing a line says is trusted. Every length, depth and count is checked before a
// value is kept, and the queue behind it has the limits of `device:PushData`.
// @tier L9 · shared
// @since v0.28

#include <engine/scene/devices/VirtualDevices.hpp>
#include <engine/script/Codec.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace engine::ecs {
	class Store;
}

namespace engine::script {
	// The version a hello has to name.
	inline constexpr uint32_t DEVICE_FEED_VERSION = 1;
	// Longest line taken, its line end not counted.
	inline constexpr size_t MAX_DEVICE_FEED_LINE = 64u * 1024u;
	// Longest token taken, in bytes.
	inline constexpr size_t MAX_DEVICE_FEED_TOKEN = 128;

	// The first line of a connection.
	struct DeviceFeedHello {
		// The host's secret.
		std::string Token;
		// What the program calls itself, for people.
		std::string Name;
	};

	// One raw sample for one source.
	struct DeviceFeedSample {
		// Which device: the one created with this `ExternalSource`.
		std::string Source;
		// Orders the samples of a source inside one connection.
		std::optional<uint64_t> Sequence;
		// The producer's own clock in seconds.
		std::optional<double> Timestamp;
		// What the device's `PreprocessData` gets.
		ScriptValue Data;
	};

	// The producer has nothing more for a source, so its device disconnects now.
	struct DeviceFeedEnd {
		// Which source.
		std::string Source;
	};

	// Any line a producer may send.
	using DeviceFeedLine = std::variant<DeviceFeedHello, DeviceFeedSample, DeviceFeedEnd>;

	// Reads one line.
	//
	// A name the message does not have is refused, so a misspelt field is an error and
	// not a silence.
	//
	// @param reason Set to words when the answer is false.
	bool ReadDeviceFeedLine(std::string_view text, DeviceFeedLine &out, std::string &reason);

	// Queues a sample for the device of its source, as `device:PushData` does.
	//
	// @param session The connection, as the host named it.
	// @return `NotFound` when no device takes the source.
	scene::VirtualDeviceRefusal
	FeedDevice(ecs::Store &store, DeviceFeedSample sample, std::string_view session);

	// Disconnects the devices a session fed and drops what it had waiting.
	//
	// @param source The one source to end, or empty for all of them.
	// @param reason What the devices' status says.
	// @return How many devices were disconnected.
	size_t EndDeviceFeed(
		ecs::Store &store, std::string_view session, std::string_view source, std::string_view reason
	);
}
