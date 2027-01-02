#pragma once

// The CPU and GPU Memory Graph panels: the shared panel of `engine::ui`, with Studio's
// readings. The client's debug panel has the same two.
//
// @tier L13 · client

#include <engine/ui/MemoryGraphPanel.hpp>

#include <client/DebugPanel.hpp>

namespace studio {
	struct MemoryGraphs {
		bool ShowCpu = false;
		bool ShowGpu = false;
		engine::ui::MemoryGraphPanel Cpu{client::CPU_MEMORY_TEXT};
		engine::ui::MemoryGraphPanel Gpu{client::GPU_MEMORY_TEXT};
	};
}
