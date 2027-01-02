#pragma once

// One row for each `render.*` setting. Read one with `core::Config::Read`, where the
// thing it shapes is built.

#include <engine/core/Flags.hpp>

#include <string_view>

namespace engine::render::settings {
	inline constexpr core::FlagDescription FRAME_RATE{
		"render.frame-rate",
		core::FlagKind::Integer,
		"-1",
		"Without a window, draw at most this many frames a second. -1 is no limit, and 0 also "
		"lifts the rests that spare the device"
	};
	inline constexpr core::FlagDescription DEPTH_FORMAT{
		"render.depth-format",
		core::FlagKind::Text,
		"D32",
		"The finest depth format to use: D32, D24 or D16. A device that lacks it uses a coarser one"
	};
	inline constexpr core::FlagDescription GPU_QUEUES{
		"render.gpu-queues",
		core::FlagKind::Text,
		"off",
		"Use the private GPU queue backend: off, serial or parallel"
	};
	inline constexpr core::FlagDescription IMAGEGRAPH_FUSION{
		"render.imagegraph-fusion",
		core::FlagKind::Boolean,
		"true",
		"Whether a moving image graph gets shaders of its own that draw many nodes at once"
	};
	inline constexpr core::FlagDescription TRACED_LIGHT{
		"render.traced-light",
		core::FlagKind::Boolean,
		"true",
		"Whether worlds may be lit by traced rays. Off draws them with the light they have without"
	};
	inline constexpr core::FlagDescription DEFORM_TIMING{
		"render.deform-timing",
		core::FlagKind::Boolean,
		"false",
		"Log the device time of mesh deformation every two seconds"
	};
	inline constexpr core::FlagDescription PROBE_DIRECTORY{
		"render.probe.dir",
		core::FlagKind::Text,
		"",
		"Write every stage of the probed frames under this folder. Empty is off"
	};
	inline constexpr core::FlagDescription PROBE_FIRST{
		"render.probe.first", core::FlagKind::Integer, "0", "The first frame to probe"
	};
	inline constexpr core::FlagDescription PROBE_LAST{
		"render.probe.last", core::FlagKind::Integer, "8", "The last frame to probe"
	};
	inline constexpr core::FlagDescription PROBE_VIEW{
		"render.probe.view", core::FlagKind::Integer, "-1", "The view slot to probe, or -1 for all"
	};
	inline constexpr core::FlagDescription PROBE_TRANSITION_FROM{
		"render.probe.transition-from",
		core::FlagKind::Text,
		"",
		"Probe the frame where the display leaves this world. Needs render.probe.transition-to"
	};
	inline constexpr core::FlagDescription PROBE_TRANSITION_TO{
		"render.probe.transition-to",
		core::FlagKind::Text,
		"",
		"Probe the frame where the display enters this world. Needs render.probe.transition-from"
	};

	inline constexpr std::string_view QUEUES_OFF = "off";
	inline constexpr std::string_view QUEUES_SERIAL = "serial";
	inline constexpr std::string_view QUEUES_PARALLEL = "parallel";
}
