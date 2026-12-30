#include "RenderSettings.hpp"

#include <engine/render/Settings.hpp>

#include <array>

namespace engine::render {
	bool DeclareFlags() {
		static constexpr std::array TABLE{
			settings::FRAME_RATE,
			settings::DEPTH_FORMAT,
			settings::GPU_QUEUES,
			settings::TRACED_LIGHT,
			settings::IMAGEGRAPH_FUSION,
			settings::DEFORM_TIMING,
			settings::PROBE_DIRECTORY,
			settings::PROBE_FIRST,
			settings::PROBE_LAST,
			settings::PROBE_VIEW,
			settings::PROBE_TRANSITION_FROM,
			settings::PROBE_TRANSITION_TO,
		};
		return core::Flags::Declare(TABLE);
	}
}
