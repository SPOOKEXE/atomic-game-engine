#pragma once

// The profilers of a running program as a page in a browser.
//
// A program that is given `--dashboard` starts one of these. It answers on `127.0.0.1` with the
// frame graphs of the processor and the graphics card, the memory graphs, the worlds with their
// tick rates, the threads, the traffic to the card and the counters. Nothing here measures by
// itself: it reads what `FrameGraph`, `GpuFrameGraph`, `HeapProfile`, `GpuTraffic`,
// `DeltaProfile` and `Metrics` collect, so the page and the panels show the same figures.
//
// What only the program's own thread may read, it hands over a few times a second:
//
//     if (Web.Due()) {
//         engine::dashboard::HostSample sample;
//         sample.Worlds = engine::dashboard::ReadWorlds(worlds, Web.Wanted().WorldDetails);
//         Web.Give(std::move(sample));
//     }
//
// Everything else happens on a thread of its own, so a slow page never holds up a frame.
//
// @tier L12 · shared

#include <engine/core/MemoryGraph.hpp>
#include <engine/core/Metrics.hpp>

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace engine::core {
	class Arguments;
}
namespace engine::net {
	struct ConnectionStats;
}
namespace engine::world {
	class Universe;
}

namespace engine::dashboard {
	// The ports a program listens on when it is asked for the page and given no port. Each is
	// one above the program's control port, so all of them run beside each other.
	//
	// @since v0.28
	//@{
	inline constexpr uint16_t DEFAULT_SERVER_PORT = 8735;
	inline constexpr uint16_t DEFAULT_CLIENT_PORT = 8737;
	inline constexpr uint16_t DEFAULT_STUDIO_PORT = 8739;
	//@}

	// @since v0.28
	struct Settings {
		// The TCP port. Zero picks a free one, readable from `Port()`.
		uint16_t Port = 0;
		// What the page calls the program: `client`, `server` or `studio`.
		std::string Program = "program";
		// What one frame of the frame graph is: `frame`, or `tick` for a server.
		std::string Unit = "frame";
		// How long one may take in milliseconds, or 0 for no line in the graph.
		float BudgetMilliseconds = 0.0f;
	};

	// A component of one world, or a system of it.
	//
	// @since v0.28
	//@{
	struct ComponentRow {
		std::string Name;
		uint64_t Rows = 0;
		uint64_t Bytes = 0;
	};
	// A system of one world and what it cost.
	struct SystemRow {
		std::string Name;
		// What it took in the world's last tick.
		float Milliseconds = 0.0f;
	};
	//@}

	// One world as it is now.
	//
	// @since v0.28
	struct WorldRow {
		std::string Name;
		// `active`, `idle`, `suspended`, `faulted` or `remote`.
		std::string State;
		// The process that holds it, or empty for this one.
		std::string Host;
		// What the program does with it, such as `shown` or `replica`.
		std::string Role;
		// Ticks a second it should run at in the state it is in.
		double TargetRate = 0.0;
		uint64_t Ticks = 0;
		// Ticks it owed and did not get.
		uint64_t DroppedTicks = 0;
		uint32_t Faults = 0;
		float LastTickMilliseconds = 0.0f;
		float SlowestTickMilliseconds = 0.0f;
		uint64_t Entities = 0;
		uint64_t Tables = 0;
		// What its entities hold in memory.
		uint64_t Bytes = 0;
		// Filled only when somebody looks: see `Wants::WorldDetails`.
		//@{
		std::vector<ComponentRow> Components;
		std::vector<SystemRow> Systems;
		//@}
	};

	// One network connection. The counts are since it was made.
	//
	// @since v0.28
	struct LinkRow {
		std::string Name;
		uint64_t BytesSent = 0;
		uint64_t BytesReceived = 0;
		uint64_t PacketsSent = 0;
		uint64_t PacketsReceived = 0;
		uint64_t PacketsLost = 0;
		uint64_t SendsLost = 0;
		uint64_t SendsRefused = 0;
		float RoundTripMilliseconds = 0.0f;
		float JitterMilliseconds = 0.0f;
		float QueueMilliseconds = 0.0f;
	};

	// What a program with a renderer knows about the graphics card.
	//
	// @since v0.28
	struct GpuFigures {
		uint64_t LiveBytes = 0;
		uint64_t BufferBytes = 0;
		uint64_t TransferBufferBytes = 0;
		uint64_t TextureBytes = 0;
		uint64_t DrawCalls = 0;
		uint64_t Triangles = 0;
	};

	// What the program hands over from its own thread.
	//
	// @since v0.28
	struct HostSample {
		std::vector<WorldRow> Worlds;
		std::vector<LinkRow> Links;
		// Images shown since the start, where that is not the same as frames of the frame
		// graph. Zero when it is, or when the program shows none.
		uint64_t ImagesShown = 0;
		bool HasGpu = false;
		GpuFigures Gpu;
		// What the program holds that no heap tag tells, and what it holds on the graphics card
		// (`render::AddGpuMemory`). Only when `Wants::Memory` asked for them. Without rows of the
		// first kind the page shows the storage of the worlds.
		//@{
		std::vector<core::MemoryRow> CpuMemory;
		std::vector<core::MemoryRow> GpuMemory;
		bool PreciseMemory = false;
		//@}
	};

	// What costs something to read and is therefore only read while a page shows it.
	//
	// @since v0.28
	struct Wants {
		bool WorldDetails = false;
		bool Memory = false;
		// Whether the memory is to be broken down below the systems.
		bool PreciseMemory = false;
	};

	// The worlds of a universe, in the order it holds them. Call on the thread that may enter
	// them.
	//
	// @since v0.28
	std::vector<WorldRow> ReadWorlds(world::Universe &worlds, bool details);

	// The row of one connection.
	//
	// @since v0.28
	LinkRow ReadLink(std::string name, const net::ConnectionStats &link);

	// `--dashboard` and `--dashboard-port PORT`, which every program has alike. The second is
	// the first with another port.
	//
	// @param usual The program's own port, one of those above.
	// @since v0.28
	//@{
	void AddFlags(core::Arguments &arguments, uint16_t usual);
	// @param port Set to the port that was asked for, and left alone when neither flag is there.
	// @return False when it is not a port.
	bool ReadFlags(const core::Arguments &arguments, uint16_t usual, int &port);
	//@}

	// The page and what it needs to know. Without `Start` it does nothing and costs one test.
	//
	// The program still switches the profilers on, because other readers in it want them too:
	// ask `IsRunning` wherever it decides that.
	//
	// @since v0.28
	class Dashboard {
	  public:
		Dashboard();
		~Dashboard();
		Dashboard(const Dashboard &) = delete;
		Dashboard &operator=(const Dashboard &) = delete;

		// Opens the port on `127.0.0.1` and starts collecting.
		//
		// @return False when the port is taken, or when the platform has no sockets.
		bool Start(const Settings &settings);

		// Closes the port. Safe on repeat calls.
		void Stop();

		bool IsRunning() const {
			return State != nullptr;
		}

		// The port that was opened, or 0.
		uint16_t Port() const;

		// `http://127.0.0.1:PORT/`, or empty.
		std::string Address() const;

		// Whether it is time for the next `Give`, four times a second.
		bool Due() const;

		// What the next sample should hold beyond the figures that cost nothing.
		Wants Wanted() const;

		void Give(HostSample sample);

		// Adds a frame's counters. Only for a program that empties `Metrics` every frame,
		// before it does. For any other the counters are read as they stand.
		void KeepCounters(std::span<const core::Counter> counters);

	  private:
		struct Impl;
		std::unique_ptr<Impl> State;
	};
}
