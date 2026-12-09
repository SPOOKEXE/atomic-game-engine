#pragma once

#include <engine/audio/Commands.hpp>
#include <engine/audio/Device.hpp>
#include <engine/audio/Graph.hpp>
#include <engine/audio/Sample.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

// Commands and a null device for the audio e2e suites, which drive the mixer
// the way a client does: by posting commands and advancing the device.
namespace engine::audio::e2e {
	inline constexpr AudioFormat STEREO{.SampleRate = 48000, .Channels = 2};
	inline constexpr size_t BLOCK = 32;

	inline std::unique_ptr<NullDevice> OpenRig() {
		DeviceSettings settings;
		settings.Format = STEREO;
		settings.BlockFrames = BLOCK;
		return OpenNullDevice(settings);
	}

	inline Command Act(CommandKind kind, NodeId target) {
		Command command;
		command.Kind = kind;
		command.Target = target;
		return command;
	}

	inline Command AddNode(NodeId id, NodeKind kind) {
		Command command = Act(CommandKind::AddNode, id);
		command.Node = kind;
		return command;
	}

	inline Command Wire(NodeId from, NodeId to) {
		Command command = Act(CommandKind::Connect, from);
		command.Second = to;
		return command;
	}

	inline Command SetSound(NodeId id, SoundRef sound) {
		Command command = Act(CommandKind::SetSound, id);
		command.Sound = std::move(sound);
		return command;
	}
}
