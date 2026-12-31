#pragma once

// The F9 debug panel: a small Dear ImGui window over the running client with
// eight tabs: CPU FrameGraph, GPU FrameGraph, CPU Memory Graph, GPU Memory Graph,
// Updates, Network Diagnostics, CPU Heap and GPU Heap. The graphs and Updates record
// only while on show.
//
// It is the host overlay of `Renderer::Render`, so it is drawn by the pipeline it
// reports on. The F3, F4 and F5 overlays stay as they are because they still
// draw when that pipeline is the thing that broke; this panel is the
// interactive view (sortable, filterable, collapsible) for a client that works.
//
// `DrawTrafficBreakdown` is shared with Studio's Network panel so both programs
// show replication traffic the same way.

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/GpuFrameGraph.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/diagnostics/DebugPanels.hpp>
#include <engine/replication/Protocol.hpp>
#include <engine/ui/MemoryGraphPanel.hpp>

#include <array>
#include <client/NetworkPanel.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct SDL_Window;
union SDL_Event;

namespace engine::ui {
	class Interface;
}

namespace client {
	// Draws one traffic table: a row per message kind with messages and bytes
	// in each direction, plus an unnamed row and a total. Call between an
	// ImGui frame's `Begin` and `End`.
	//
	// @param id        Unique ImGui table id.
	// @param inbound   Messages received (or delivered downstream).
	// @param outbound  Messages sent (or acknowledged upstream).
	// @param inLabel   Column heading for the inbound pair.
	// @param outLabel  Column heading for the outbound pair.
	void DrawTrafficBreakdown(
		const char *id,
		const engine::replication::TrafficBreakdown &inbound,
		const engine::replication::TrafficBreakdown &outbound,
		const char *inLabel = "in",
		const char *outLabel = "out"
	);

	// Bytes as B, KiB, MiB or GiB with one decimal.
	std::string FormatBytes(uint64_t bytes);

	// One world's row in the CPU Heap tab.
	struct DebugWorldMemory {
		std::string Name;
		size_t Entities = 0;
		size_t Tables = 0;
		size_t ResidentBytes = 0;

		// Per component: registered name, live rows and resident column bytes.
		struct Component {
			std::string Name;
			size_t Rows = 0;
			size_t Bytes = 0;
		};
		std::vector<Component> Components;
	};

	// One frame graph span, with its name copied so a paused panel holds it.
	struct DebugSpan {
		std::string Name;
		uint32_t Depth = 0;
		float Milliseconds = 0.0f;
		float SelfMilliseconds = 0.0f;
	};

	// Everything the panel shows, gathered by the client once per frame while
	// the panel is open.
	struct DebugPanelSample {
		// CPU FrameGraph tab.
		float FrameMilliseconds = 0.0f;
		float UnmarkedMilliseconds = 0.0f;
		std::vector<DebugSpan> Spans;
		// The same frame with one bar to a system. Both, so that a held frame can be
		// looked at either way.
		std::vector<DebugSpan> SystemSpans;

		// GPU FrameGraph tab: the newest device frame, one row per range.
		// `GpuFresh` false means nothing resolved this frame; the panel keeps
		// what it showed.
		bool GpuFresh = false;
		float GpuMilliseconds = 0.0f;
		size_t GpuDropped = 0;
		std::vector<DebugSpan> GpuSpans;

		// Updates tab: every place that updated something since the tab came up.
		std::vector<engine::core::DeltaNode> Updates;
		uint64_t UpdateFrames = 0;

		// Network Diagnostics tab. `Connected` false shows a single line.
		bool Connected = false;
		engine::render::NetworkStatistics Link;
		NetworkPanelSample Network;
		std::vector<engine::net::NetworkProfile> Profiles;

		// CPU Heap tab. `ResidentBytes` needs no allocator hooks; `Heap` does.
		uint64_t ResidentBytes = 0;
		engine::core::HeapTotals Heap;
		bool HeapCompiledIn = false;
		std::vector<DebugWorldMemory> Worlds;

		// GPU Heap tab, and with precise on, bytes per creating heap tag.
		engine::render::GpuMemoryStatistics Gpu;
		std::vector<engine::render::GpuMemoryTag> GpuTags;
	};

	// What the two memory graphs say of their figures, here and in Studio.
	//
	// @since v0.28
	//@{
	inline constexpr engine::ui::MemoryGraphText CPU_MEMORY_TEXT{
		.Meaning = "The memory of this process that is in RAM now, by the system that asked for it.",
		.Uncounted = "In RAM and in no figure here: code, stacks, the graphics driver, and what the\n"
					 "allocator keeps for later. Outside a dev build, also all that has no size of its own.",
	};
	inline constexpr engine::ui::MemoryGraphText GPU_MEMORY_TEXT{
		.Meaning = "Buffers and textures as they were asked for, by the system that asked.\n"
				   "The driver sets some more aside, which it does not tell.",
	};
	//@}

	// The panel and its ImGui context. The context is made on first open, so a
	// client that never presses F9 pays nothing.
	class DebugPanel {
	  public:
		DebugPanel();
		~DebugPanel();
		DebugPanel(const DebugPanel &) = delete;
		DebugPanel &operator=(const DebugPanel &) = delete;

		// Opens or closes. Opening builds the ImGui context the first time.
		//
		// @return `false` when opening failed (no window, so no context).
		bool Toggle(engine::render::Renderer &renderer, SDL_Window *window);

		bool IsOpen() const {
			return Open;
		}

		// Whether the GPU FrameGraph tab is on show, enabled and not paused:
		// the only time the client asks the renderer for timestamps.
		bool RecordsGpu() const {
			return Open && GpuTabShown && GpuEnabled && !Paused;
		}
		bool GpuPrecise() const {
			return GpuPreciseBreakdown;
		}
		// Whether the CPU FrameGraph tab is on show and not paused.
		bool RecordsCpu() const {
			return Open && CpuTabShown && !Paused;
		}
		// Whether the Updates tab is on show. Pausing holds the picture and counts on,
		// because the profiler forgets everything when it is switched off.
		bool RecordsUpdates() const {
			return Open && UpdatesTabShown;
		}
		// Whether the GPU Heap tab wants per-tag rows.
		bool GpuHeapPrecise() const {
			return Open && GpuHeapTabShown && GpuHeapPreciseRows;
		}

		// The memory graph tabs. The client takes a reading when one says `Due`.
		//@{
		engine::ui::MemoryGraphPanel CpuMemory{CPU_MEMORY_TEXT};
		engine::ui::MemoryGraphPanel GpuMemory{GPU_MEMORY_TEXT};
		//@}

		// Hands an SDL event to ImGui while open.
		//
		// @return `true` when ImGui wants it and the game should not see it.
		bool ProcessEvent(const SDL_Event &event);

		// Whether somebody is writing in one of its filters.
		bool IsTypedIn() const;

		// Builds this frame's window. Call once per frame before `Render`.
		//
		// @return What was asked of the simulated network this frame.
		NetworkPanelChoice Draw(const DebugPanelSample &sample);

		// The host overlay to pass to `Renderer::Render`, or null while closed.
		engine::render::FrameOverlayHook *Hook();

		// Releases the ImGui context. Call before the renderer shuts down.
		void Shutdown();

	  private:
		void DrawUpdates(const DebugPanelSample &shown);
		void DrawMemoryGraph(engine::ui::MemoryGraphPanel &panel);

		bool Open = false;
		std::unique_ptr<engine::ui::Interface> Ui;

		// Frame Graph tab controls.
		std::array<char, 64> SpanFilter{};
		float MinimumMilliseconds = 0.0f;
		int DepthLimit = 6;
		bool CpuPreciseBreakdown = true;
		bool Paused = false;
		DebugPanelSample Held;
		uint64_t LastDrawNanoseconds = 0;

		// Which tab drew last frame. Recording follows these.
		bool CpuTabShown = false;
		bool GpuTabShown = false;
		bool GpuHeapTabShown = false;
		bool UpdatesTabShown = false;

		// GPU FrameGraph tab switches.
		bool GpuEnabled = true;
		bool GpuPreciseBreakdown = false;

		// GPU Heap tab switch.
		bool GpuHeapPreciseRows = false;

		// Updates tab controls.
		std::array<char, 64> UpdateFilter{};
		bool OnlySuspectUpdates = false;

		// CPU Heap tab control.
		std::array<char, 64> ComponentFilter{};
	};
}
