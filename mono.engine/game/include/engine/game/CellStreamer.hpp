#pragma once

// Moves streaming cells in and out of one live world.
//
// One streamer serves one store, on the thread that owns it. Every tick it
// turns interest into demand, drives each cell through `world::CellState`, and
// applies finished cells at one barrier in cell name order. Fetching is the
// caller's delivery client's, parsing may run on `parallel::Jobs`, and neither
// touches the store: a cell is complete or it is not there.
//
// Three roles share the one path:
//
// - **The authority holds every cell.** `LoadAll` puts a partitioned world back
//   together before play and nothing is ever let go, so no I/O can change what
//   the simulation sees.
// - **A viewer builds scenery.** A baked `PresentationOnly` cell is built from
//   its bundle as instances of this viewer's own. Every other cell is the
//   authority's, and its state here is whether its rows have arrived.
// - **A preview only measures.** The document is whole in an editor, so the
//   demand is shown and nothing is moved.
//
// `WorldStreamingService` is where settings and cells are authored and
// `scene::CellResidency` is where the state is read.
//
// @tier L12 · shared

#include <engine/assets/CellBundle.hpp>
#include <engine/assets/ContentHash.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/game/Game.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/world/CellDemand.hpp>
#include <engine/world/CellSpace.hpp>
#include <engine/world/CellState.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::game {

	// Where one bundle request has got to.
	enum class CellFetch : uint8_t {
		Pending,
		Ready,
		Failed,
	};

	// The delivery client a streamer asks, as the five calls it makes.
	//
	// This module links no transport, so a product passes its client through
	// `CellSourceOf`.
	struct CellSource {
		// Whether the catalogue describes a name. True while there is no
		// catalogue yet.
		std::function<bool(std::string_view)> Knows;
		// Starts a fetch. The number is never zero.
		std::function<uint64_t(std::string_view)> Request;
		// Where a fetch has got to.
		std::function<CellFetch(uint64_t)> StateOf;
		// Takes a ready fetch's bytes.
		std::function<std::optional<std::vector<std::byte>>(uint64_t)> Take;
		// Drops a fetch nobody wants.
		std::function<void(uint64_t)> Cancel;
	};

	// The calls above over a `delivery::AssetClient`, which has to outlive it.
	template <class Client> CellSource CellSourceOf(Client &client) {
		using Id = decltype(client.Request(std::string_view{}));
		using State = decltype(client.StateOf(Id{}));
		return {
			[&client](std::string_view name) {
				const auto *catalogue = client.Catalogue();
				return catalogue == nullptr || catalogue->Find(name) != nullptr;
			},
			[&client](std::string_view name) { return client.Request(name).Value; },
			[&client](uint64_t request) {
				const State state = client.StateOf(Id{request});
				return state == State::Ready	 ? CellFetch::Ready
					   : state == State::Pending ? CellFetch::Pending
												 : CellFetch::Failed;
			},
			[&client](uint64_t request) -> std::optional<std::vector<std::byte>> {
				auto asset = client.Take(Id{request});
				if (!asset) return std::nullopt;
				return std::move(asset->Bytes);
			},
			[&client](uint64_t request) { (void)client.Cancel(Id{request}); },
		};
	}

	// What a streamer is for. See the top of this header.
	enum class CellRole : uint8_t {
		Authority,
		Viewer,
		Preview,
	};

	// How one streamer works.
	struct CellStreamerSettings {
		// What it is for.
		CellRole Role = CellRole::Viewer;
		// Fetches in flight at once.
		uint32_t MaximumRequests = 16;
		// How a failed cell is tried again.
		world::CellRetryPolicy Retry;
	};

	// What a streamer has done since it was made.
	struct CellStreamerCounters {
		// Bundle fetches started, and those that were a retry.
		uint64_t Requests = 0;
		uint64_t Retries = 0;
		// Cells checked, published and failed.
		uint64_t Prepared = 0;
		uint64_t Published = 0;
		uint64_t Failed = 0;
		// Cooling cells wanted again before they were let go.
		uint64_t Reactivated = 0;
		// Cells replaced by a newer bundle while they were live.
		uint64_t Replaced = 0;
	};

	// What is live and waiting right now.
	struct CellStreamerState {
		// Declared cells by `world::CellState`.
		std::array<uint32_t, 8> Cells{};
		// Cells wanted this tick.
		uint32_t Wanted = 0;
		// Bundle bytes published, and bytes checked and waiting.
		uint64_t ActiveBytes = 0;
		uint64_t StagedBytes = 0;
		// Wanted cells a budget kept out.
		uint32_t Refused = 0;
		// References whose target is not live.
		uint32_t Unresolved = 0;
		// What the last resolve left out.
		world::DemandReport Demand;
	};

	// One cell, checked and waiting for a barrier.
	struct PreparedCell {
		// The bundle without its document.
		assets::CellBundle Bundle;
		// The document, parsed and checked.
		PreparedInstanceForest Forest;
		// The encoded size, which is what budgets count.
		uint64_t Bytes = 0;
	};

	// Reads a bundle into a checked cell. Touches no store, so a worker may.
	//
	// @param cell    What the authority declared.
	// @param grid    The grid the world is cut by.
	// @param scenery Whether the cell may hold scenery only.
	// @param error   Why, for a log.
	// @return `None` on success, and then `out` is written.
	world::CellFailure PrepareCell(
		std::span<const std::byte> bytes,
		const scene::StreamingCellDeclaration &cell,
		const world::CellGrid &grid,
		bool scenery,
		PreparedCell &out,
		std::string &error
	);

	// What opening a streamed world did.
	struct CellOpenReport {
		// Cells put back from their bundles.
		uint64_t Loaded = 0;
		// Subtrees with a home cell.
		uint64_t Members = 0;
		// Scenery cells viewers build themselves.
		uint32_t Scenery = 0;
		// Scenery cells whose bundle is missing or is not what the world holds,
		// which are sent to viewers like any other.
		uint32_t Unmatched = 0;
	};

	// Makes a world that streams ready to play: puts back the cells its document
	// left out, gives every authored subtree its home cell, and settles which
	// scenery cells viewers build for themselves. A world that does not stream
	// is left alone.
	//
	// Call it once, after a load and before scripts and physics see the world.
	//
	// @param place  The name the world was baked under.
	// @param source Where bundles come from, or null for a host with no content.
	// @param pump   Moves the delivery client along. False to give up.
	// @param viewersBuildScenery True for a host whose viewers hold copies of
	//               the world, false where the world shown is this one.
	// @return False with `error` set when a cell the document left out cannot be
	//         put back. The world is then as it was read.
	bool OpenStreamedWorld(
		ecs::Store &store,
		std::string_view place,
		const CellSource *source,
		const std::function<bool()> &pump,
		bool viewersBuildScenery,
		CellOpenReport &report,
		std::string &error
	);

	// Paces a host that has nothing to do but wait for a delivery client.
	class CellPatience {
	  public:
		// Sleeps a moment when nothing happened.
		//
		// @param heard Whether anything was delivered since the last call.
		// @return False once the source has been silent for a minute.
		bool Wait(bool heard);

	  private:
		double Heard = -1.0;
	};

	// As above, through a `delivery::AssetClient`, or null for a host with no
	// content. Returns when every cell is in.
	template <class Client>
	bool OpenStreamedWorld(
		ecs::Store &store,
		std::string_view place,
		Client *client,
		bool viewersBuildScenery,
		CellOpenReport &report,
		std::string &error
	) {
		CellPatience patience;
		// Which bundles there are is known only from a catalogue.
		if (client != nullptr)
			while (!client->Ready() && patience.Wait(client->Pump() != 0)) {}
		const bool ready = client != nullptr && client->Ready();
		const CellSource source = ready ? CellSourceOf(*client) : CellSource{};
		return OpenStreamedWorld(
			store,
			place,
			ready ? &source : nullptr,
			[&] { return patience.Wait(client->Pump() != 0); },
			viewersBuildScenery,
			report,
			error
		);
	}

	// Whether a world has anything for `OpenStreamedWorld` to do, so a host can
	// leave its delivery client unmade.
	bool IsStreamedWorld(const ecs::Store &store);

	// Streams one world.
	class CellStreamer {
	  public:
		explicit CellStreamer(CellStreamerSettings settings = {});
		~CellStreamer();
		CellStreamer(const CellStreamer &) = delete;
		CellStreamer &operator=(const CellStreamer &) = delete;

		// Runs one barrier.
		//
		// @param source  Where bundles come from, or null when there is nowhere.
		//                Cells that need one then stay as they are.
		// @param sources Who is asking, in any order.
		void
		Tick(ecs::Store &store, const CellSource *source, std::span<const world::InterestSource> sources);

		// Puts every missing cell of a partitioned world back, in one go: the
		// result is the world the document was cut from. Does nothing for a
		// world that is whole.
		//
		// Bundles may arrive in any order and are applied in cell name order, so
		// the result does not depend on it. A refusal leaves the world as it was
		// read.
		//
		// @param pump Moves the delivery client along. False to give up.
		// @param error Which cell was refused and why.
		bool LoadAll(
			ecs::Store &store, const CellSource &source, const std::function<bool()> &pump, std::string &error
		);

		// Lets go of everything this streamer built and drops what is in flight.
		// Call it before the source or the store goes.
		void Clear(ecs::Store &store, const CellSource *source);

		// Drops what is in flight without asking a source. Call it when the
		// source is replaced: its numbers mean nothing to the next one.
		void ForgetFetches();

		// Every published asset a live or waiting cell names, once each, in name
		// order. A content client keeps these resident, so one asset used by ten
		// cells is fetched once and goes with the last of them.
		void LeasedContent(std::vector<core::Name> &out) const;

		// Moves when `LeasedContent` would answer differently.
		uint64_t LeaseRevision() const {
			return Leases.Revision;
		}

		// What it has done.
		const CellStreamerCounters &Counters() const {
			return Counted;
		}

		// What is live and waiting.
		const CellStreamerState &State() const {
			return Current;
		}

		// This tick's demand, in service order.
		std::span<const world::CellDemand> Demand() const {
			return Wanted;
		}

	  private:
		// One bundle on its way.
		struct Fetch {
			uint64_t Request = 0;
			std::array<uint8_t, 32> Root{};
			std::vector<std::byte> Bytes;
			std::unique_ptr<PreparedCell> Prepared;

			bool IsIdle() const {
				return Request == 0 && Bytes.empty() && Prepared == nullptr;
			}
		};

		// One declared cell.
		struct Cell {
			scene::CellResidency Row;
			Fetch Incoming;
			// What is published, and from which bundle.
			std::vector<ecs::Entity> Roots;
			std::array<uint8_t, 32> Root{};
			std::vector<std::string> Anchors;
			std::vector<core::Name> Assets;
			std::vector<uint32_t> Requires;
			uint64_t CooledTick = 0;
			bool Dirty = true;
			bool IsWanted = false;
			bool IsAdmitted = false;
			bool PlaceholderHidden = false;
			// The placeholder the three below are about, which the row may no longer
			// name.
			ecs::Entity StandInPart;
			// How much of the placeholder's hidden parts the cell itself asks for,
			// and what they were last told, which a far placeholder has a say in.
			float StandIn = 0.0f;
			float StandInShown = 0.0f;
		};

		// One far placeholder and the cells that share it.
		struct FarStandIn {
			ecs::Entity Instance;
			// Around all of its cells.
			core::AABB Box;
			std::vector<uint32_t> Cells;
			// Whether it is far enough and nothing of it is loaded, and how much of
			// it is drawn.
			bool Wanted = false;
			float Shown = 0.0f;
			// Whether the part has been told so.
			bool Told = false;
		};

		// A reference from one cell, or from the always-loaded part, to something
		// in a cell.
		struct Link {
			ecs::Entity Holder;
			core::Name Property;
			core::Name Component;
			bool Resolved = false;
		};

		struct LeaseTable {
			std::map<std::string, uint32_t, std::less<>> Counts;
			uint64_t Revision = 0;
		};

		void Refresh(ecs::Store &store, const CellSource *source);
		bool BuildsHere(uint32_t cell) const;
		void Step(Cell &cell, world::CellState to);
		void Fail(uint32_t cell, world::CellFailure why, uint64_t tick, const std::string &detail);
		void DropFetch(Cell &cell, const CellSource *source);
		void FollowRegions(ecs::Store &store);
		void ObserveMembers(ecs::Store &store);
		void Admit(const ecs::Store &store);
		void Fetches(ecs::Store &store, const CellSource *source);
		void PrepareArrivals(ecs::Store &store);
		void Evict(ecs::Store &store);
		void Publish(ecs::Store &store);
		world::CellFailure PublishCell(ecs::Store &store, uint32_t cell, std::string &error);
		void RemoveCell(ecs::Store &store, Cell &cell);
		void Resolve(ecs::Store &store, const std::string &target, ecs::Entity found);
		void ResolveWaiting(ecs::Store &store);
		void ShowPlaceholders(ecs::Store &store, std::span<const world::InterestSource> sources);
		void WriteRows(ecs::Store &store);
		void Lease(const std::vector<core::Name> &names, int step);

		CellStreamerSettings Options;
		// arch-waiver ecs-copy: the settings this streamer last read, taken again when the
		// declared version moves.
		scene::StreamingSettings Settings;
		scene::StreamingIndex Index;
		// arch-waiver ecs-copy: the declarations `Index` was built from, in its order,
		// taken again when the declared version moves.
		std::vector<scene::StreamingCellDeclaration> Declared;
		std::vector<FarStandIn> Far;
		// Which of them each cell shares, or `NEVER_FAR`.
		static constexpr uint32_t NEVER_FAR = ~0u;
		std::vector<uint32_t> FarOf;
		// Whether what stands in has been shown once, which it is at once.
		bool Standing = false;
		uint64_t DeclaredVersion = 0;
		bool HasIndex = false;
		uint64_t MemberVersion = 0;
		std::vector<Cell> Cells;
		// Cells that are wanted or hold something, by position. What a tick walks.
		std::vector<uint32_t> Busy;
		world::CellDemandResolver Resolver;
		std::vector<world::CellDemand> Wanted;
		std::vector<uint8_t> WasWanted;
		std::vector<scene::StreamingEvent> Events;
		// What the regions ask for, and those that did last time, by number.
		std::vector<world::CellHold> Holds;
		std::vector<uint32_t> Held;
		// The groups this viewer had all of at the last tick, sorted.
		std::vector<uint32_t> Passed;
		std::multimap<std::string, Link, std::less<>> Links;
		std::unordered_map<std::string, ecs::Entity> Anchored;
		LeaseTable Leases;
		CellStreamerCounters Counted;
		CellStreamerState Current;
	};
}
