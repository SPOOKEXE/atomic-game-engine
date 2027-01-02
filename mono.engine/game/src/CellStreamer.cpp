#include "WorldPartition.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Clock.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CellBake.hpp>
#include <engine/game/CellStreamer.hpp>
#include <engine/game/Values.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldOrigin.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <thread>
#include <tuple>
#include <unordered_set>
#include <utility>

namespace engine::game {

	namespace {
		using assets::CellBundle;
		using assets::CellBundleStatus;
		using ecs::Entity;
		using ecs::NULL_ENTITY;
		using ecs::Store;
		using world::CellFailure;
		using world::CellState;

		constexpr uint64_t NEVER = std::numeric_limits<uint64_t>::max();
		constexpr uint64_t MEBIBYTE = 1024u * 1024u;

		// How much closer a live cell counts as when a budget has to choose, so
		// two cells at one distance do not take turns.
		constexpr float LIVE_ADVANTAGE = 0.9f;

		CellFailure FailureOf(CellBundleStatus status) {
			switch (status) {
			case CellBundleStatus::Ok:
				return CellFailure::None;
			case CellBundleStatus::Malformed:
				return CellFailure::Malformed;
			case CellBundleStatus::UnsupportedVersion:
				return CellFailure::UnsupportedVersion;
			case CellBundleStatus::RootMismatch:
				return CellFailure::RootMismatch;
			case CellBundleStatus::OverLimit:
				return CellFailure::OverLimit;
			}
			return CellFailure::Malformed;
		}

		// Whether a document holds nothing but classes a viewer may make for
		// scenery. Values are checked when it is built.
		bool IsSceneryDocument(const XmlDocument &document, std::string &error) {
			const ecs::ClassId script = ecs::Classes::Find(core::Name("LuaSourceContainer"));
			for (const XmlElement &element : document.Elements) {
				if (element.Name == "Sources") {
					error = "a scenery cell carries a script";
					return false;
				}
				if (element.Name != "Item") continue;
				const ecs::ClassId klass = ecs::Classes::Find(core::Name(element.Attribute("class")));
				if (!klass.IsValid() || !ecs::Classes::Describe(klass).Creatable ||
					ecs::Classes::IsA(klass, scene::ServiceClass()) ||
					(script.IsValid() && ecs::Classes::IsA(klass, script))) {
					error = "a scenery cell holds a '" + std::string(element.Attribute("class")) + "'";
					return false;
				}
			}
			return true;
		}

		// Whether every number in a document is finite. Numbers are written in
		// digits, so a value that spells one out is one this format never wrote.
		bool IsFiniteDocument(const XmlDocument &document, std::string &error) {
			for (const XmlElement &element : document.Elements) {
				ecs::PropertyType type = ecs::PropertyType::Opaque;
				if (!element.HasAttribute("type") || !TypeFromTag(element.Attribute("type"), type)) continue;
				switch (type) {
				case ecs::PropertyType::String:
				case ecs::PropertyType::Name:
				case ecs::PropertyType::Enum:
				case ecs::PropertyType::Bool:
				case ecs::PropertyType::Opaque:
					continue;
				default:
					break;
				}
				for (const char *word : {"n", "N", "i", "I"}) {
					if (element.Text.find(word) == std::string::npos) continue;
					error = "'" + std::string(element.Attribute("name")) + "' is not a finite number";
					return false;
				}
			}
			return true;
		}

		bool HasReason(uint32_t reasons, world::InterestKind kind) {
			return (reasons & (1u << static_cast<uint32_t>(kind))) != 0;
		}

		uint64_t TicksOf(float seconds, float step) {
			return static_cast<uint64_t>(std::ceil(seconds / step));
		}

		float StepOf(const Store &store) {
			return store.Time().Delta > 0.0f ? store.Time().Delta : 1.0f / 60.0f;
		}

		// Shows this much of what stands in for a cell. A part that is `Visible` by
		// itself is whole or, when `hidden`, gone.
		void ShowStandIn(Store &store, Entity instance, float share, bool hidden) {
			if (!store.Alive(instance)) return;
			std::vector<Entity> parts{instance};
			store.EachDescendant(instance, [&](Entity part) { parts.push_back(part); });
			for (const Entity part : parts) {
				const auto *visual = store.Get<scene::Visual>(part);
				if (visual == nullptr) continue;
				if (visual->Visible)
					(void)scene::SetLocalTransparency(store, part, hidden ? 1.0f : 0.0f);
				else
					(void)scene::SetLocalReveal(store, part, share);
			}
		}
	}

	CellFailure PrepareCell(
		std::span<const std::byte> bytes,
		const scene::StreamingCellDeclaration &cell,
		const world::CellGrid &grid,
		bool scenery,
		PreparedCell &out,
		std::string &error
	) {
		if (bytes.size() > CellBundle::MAXIMUM_BYTES) {
			error = "the bundle is too large";
			return CellFailure::OverLimit;
		}
		if (assets::Hasher::Of(bytes).Digest != cell.Root) {
			error = "the bundle is not the one the cell names";
			return CellFailure::RootMismatch;
		}
		PreparedCell prepared;
		prepared.Bytes = bytes.size();
		CellBundle &bundle = prepared.Bundle;
		if (const CellBundleStatus status = CellBundle::Read(bytes, bundle); status != CellBundleStatus::Ok) {
			error = assets::Describe(status);
			return FailureOf(status);
		}
		const std::array<int32_t, 3> at{cell.Coordinate.X, cell.Coordinate.Y, cell.Coordinate.Z};
		const std::optional<world::ParsedCellName> named = world::ParseCellName(bundle.Cell);
		if (bundle.Coordinate != at || !named || named->Coordinate != cell.Coordinate ||
			bundle.CellSize != std::array<float, 3>{grid.Size.X, grid.Size.Y, grid.Size.Z}) {
			error = "the bundle was baked for '" + bundle.Cell + "' or for another cell size";
			return CellFailure::WrongCell;
		}
		if (bundle.DocumentVersion == 0 || bundle.DocumentVersion > FORMAT_VERSION) {
			error = "its document is format " + std::to_string(bundle.DocumentVersion);
			return CellFailure::UnsupportedVersion;
		}
		if (!PrepareInstanceForest(bundle.Document, prepared.Forest, error)) return CellFailure::Malformed;
		bundle.Document = {};
		if (prepared.Forest.Instances != bundle.EntityCount ||
			prepared.Forest.Roots.size() != bundle.Roots.size()) {
			error = "the header does not describe the document";
			return CellFailure::Malformed;
		}
		std::unordered_set<uint32_t> roots(prepared.Forest.Roots.begin(), prepared.Forest.Roots.end());
		for (const assets::CellRoot &root : bundle.Roots) {
			if (roots.erase(root.Item) == 0) {
				error = "'" + root.Name + "' is not a root of the document";
				return CellFailure::Malformed;
			}
		}
		if (!IsFiniteDocument(prepared.Forest.Document, error)) return CellFailure::Malformed;
		if (scenery && !IsSceneryDocument(prepared.Forest.Document, error)) return CellFailure::Malformed;
		out = std::move(prepared);
		return CellFailure::None;
	}

	CellStreamer::CellStreamer(CellStreamerSettings settings) : Options(settings) {}

	CellStreamer::~CellStreamer() = default;

	bool CellStreamer::BuildsHere(uint32_t cell) const {
		return Options.Role == CellRole::Viewer && Settings.SceneryFromBundles &&
			   Declared[cell].Policy == world::CellPolicy::PresentationOnly && Declared[cell].IsBaked();
	}

	void CellStreamer::Step(Cell &cell, CellState to) {
		if (!cell.Row.Life.Advance(to)) return;
		cell.Dirty = true;
	}

	void CellStreamer::DropFetch(Cell &cell, const CellSource *source) {
		if (cell.Incoming.IsIdle()) return;
		if (cell.Incoming.Request != 0 && source != nullptr) source->Cancel(cell.Incoming.Request);
		cell.Incoming = {};
	}

	void CellStreamer::Fail(uint32_t index, CellFailure why, uint64_t tick, const std::string &detail) {
		Cell &cell = Cells[index];
		cell.Incoming = {};
		scene::CellResidency &row = cell.Row;
		row.Failure = why;
		row.Attempts++;
		const uint64_t delay = world::IsTransient(why)
								   ? world::RetryDelayTicks(Options.Retry, Index.Names[index], row.Attempts)
								   : 0;
		row.RetryTick = delay == 0 ? NEVER : tick + delay;
		cell.Dirty = true;
		Counted.Failed++;
		// A live cell whose replacement failed is still live.
		if (cell.Roots.empty()) Step(cell, CellState::Failed);
		Events.push_back(
			{Index.Cells[index].Coordinate, scene::StreamingEventKind::Failed, why, row.Life.Revision}
		);
		ENGINE_WARN(
			"streaming: cell '{}' failed, {}{}{}",
			Index.Names[index],
			world::Describe(why),
			detail.empty() ? "" : ": ",
			detail
		);
	}

	void CellStreamer::Lease(const std::vector<core::Name> &names, int step) {
		for (const core::Name name : names) {
			const auto [entry, fresh] = Leases.Counts.try_emplace(std::string(name.Text()), 0u);
			if (fresh) Leases.Revision++;
			entry->second = static_cast<uint32_t>(static_cast<int64_t>(entry->second) + step);
			if (entry->second != 0) continue;
			Leases.Counts.erase(entry);
			Leases.Revision++;
		}
	}

	void CellStreamer::LeasedContent(std::vector<core::Name> &out) const {
		out.reserve(out.size() + Leases.Counts.size());
		for (const auto &[name, count] : Leases.Counts)
			out.emplace_back(name);
	}

	void CellStreamer::Refresh(Store &store, const CellSource *source) {
		const uint64_t version = scene::StreamingDeclarationVersion(store);
		if (HasIndex && version == DeclaredVersion) return;
		DeclaredVersion = version;
		HasIndex = true;

		std::map<world::CellCoordinate, Cell> before;
		for (size_t cell = 0; cell < Cells.size(); cell++)
			before.emplace(Index.Cells[cell].Coordinate, std::move(Cells[cell]));
		const core::Vector3 size = Settings.CellSize;
		Settings = scene::StreamingSettingsOf(store);
		const bool regridded = size != Settings.CellSize;
		scene::BuildStreamingIndex(store, Index);
		if (Index.Refused != 0)
			ENGINE_WARN("streaming: {} cells repeat a coordinate and are ignored", Index.Refused);

		const size_t count = Index.Rows.size();
		Cells.clear();
		Cells.resize(count);
		Declared.resize(count);
		WasWanted.assign(count, 0);
		Wanted.clear();
		Busy.clear();
		const bool whole = Options.Role != CellRole::Viewer && store.Resource<CellPartition>() == nullptr;
		for (size_t at = 0; at < count; at++) {
			const auto cell = static_cast<uint32_t>(at);
			Declared[cell] = *store.Get<scene::StreamingCellDeclaration>(Index.Rows[cell]);
			if (const auto found = before.find(Index.Cells[cell].Coordinate); found != before.end()) {
				Cells[cell] = std::move(found->second);
				before.erase(found);
			}
			Cell &now = Cells[cell];
			now.Dirty = true;
			WasWanted[cell] = now.IsWanted ? 1 : 0;
			// Content this viewer may no longer build, or built on another grid.
			if ((!BuildsHere(cell) || regridded) && (!now.Roots.empty() || !now.Incoming.IsIdle())) {
				DropFetch(now, source);
				RemoveCell(store, now);
				now.Row.Life.State = CellState::Absent;
				now.Row.Life.Revision++;
			}
			// A new bundle is a new chance for one that could not load.
			if (BuildsHere(cell) && now.Root != Declared[cell].Root &&
				(now.Row.Failure != CellFailure::None || now.Row.Attempts != 0)) {
				now.Row.Failure = CellFailure::None;
				now.Row.Attempts = 0;
				now.Row.RetryTick = 0;
			}
			if (whole)
				for (const CellState to :
					 {CellState::Requested, CellState::Preparing, CellState::Staged, CellState::Active})
					Step(now, to);
			if (BuildsHere(cell) || now.IsWanted) Busy.push_back(cell);
		}
		for (auto &[coordinate, gone] : before) {
			DropFetch(gone, source);
			RemoveCell(store, gone);
			ShowStandIn(store, gone.StandInPart, 0.0f, false);
		}
		MemberVersion = 0;

		// Far placeholders keep how much of them is drawn.
		std::map<uint64_t, uint32_t> known;
		std::vector<FarStandIn> last;
		last.swap(Far);
		FarOf.assign(count, NEVER_FAR);
		for (size_t at = 0; at < count; at++) {
			const Entity instance = Declared[at].FarPlaceholder;
			// A group is wherever its region is, so it has no distance of its own.
			if (instance == NULL_ENTITY || world::IsGroup(Index.Cells[at].Coordinate)) continue;
			const core::AABB box = Index.Grid.BoundsOf(Index.Cells[at].Coordinate);
			const auto [found, fresh] = known.try_emplace(instance.Id, static_cast<uint32_t>(Far.size()));
			if (fresh) {
				Far.push_back({.Instance = instance, .Box = box, .Cells = {}});
				const auto old = std::ranges::find(last, instance, &FarStandIn::Instance);
				if (old != last.end()) {
					Far.back().Wanted = old->Wanted;
					Far.back().Told = old->Told;
					Far.back().Shown = old->Shown;
				}
			}
			FarStandIn &far = Far[found->second];
			far.Box = far.Box.Union(box);
			far.Cells.push_back(static_cast<uint32_t>(at));
			FarOf[at] = found->second;
		}
		// One that no cell names any more is an ordinary part again.
		for (const FarStandIn &gone : last)
			if (gone.Told && !known.contains(gone.Instance.Id))
				ShowStandIn(store, gone.Instance, 0.0f, false);
	}

	void CellStreamer::ObserveMembers(Store &store) {
		const uint64_t version = store.ComponentMutationVersion(ecs::Components::Of<scene::CellMember>()) + 1;
		if (version == MemberVersion) return;
		MemberVersion = version;
		std::vector<uint32_t> live(Cells.size(), 0);
		store.Each<const scene::CellMember>([&](Entity root, const scene::CellMember &member) {
			if (store.Has<ecs::ClientLocal>(root)) return;
			if (const auto cell = Index.ByCoordinate.Find(member.Home)) live[*cell]++;
		});
		for (size_t at = 0; at < Cells.size(); at++) {
			const auto index = static_cast<uint32_t>(at);
			Cell &cell = Cells[at];
			if (BuildsHere(index)) continue;
			if (cell.Row.Entities != live[at]) {
				cell.Row.Entities = live[at];
				cell.Dirty = true;
			}
			const bool active = cell.Row.Life.State == CellState::Active;
			if ((live[at] != 0) == active) continue;
			if (active) {
				Step(cell, CellState::Cooling);
				Step(cell, CellState::Evicting);
				Step(cell, CellState::Absent);
			} else {
				for (const CellState to :
					 {CellState::Requested, CellState::Preparing, CellState::Staged, CellState::Active})
					Step(cell, to);
			}
			Events.push_back(
				{Index.Cells[at].Coordinate,
				 active ? scene::StreamingEventKind::Deactivated : scene::StreamingEventKind::Activated,
				 CellFailure::None,
				 cell.Row.Life.Revision}
			);
		}
	}

	void CellStreamer::Admit(const Store &store) {
		struct Candidate {
			world::CellPriority Class;
			float Distance;
			float Bias;
			uint32_t Cell;
		};
		std::vector<Candidate> order;
		const uint64_t tick = store.Time().Tick;
		for (const world::CellDemand &demand : Wanted) {
			if (!BuildsHere(demand.Cell)) continue;
			const Cell &cell = Cells[demand.Cell];
			if (cell.Row.Life.State == CellState::Absent && cell.Row.RetryTick > tick) continue;
			order.push_back(
				{demand.Class,
				 cell.Roots.empty() ? demand.Distance : demand.Distance * LIVE_ADVANTAGE,
				 demand.PriorityBias,
				 demand.Cell}
			);
		}
		std::sort(order.begin(), order.end(), [](const Candidate &left, const Candidate &right) {
			return std::tie(left.Class, left.Distance, right.Bias, left.Cell) <
				   std::tie(right.Class, right.Distance, left.Bias, right.Cell);
		});
		const uint64_t budget = static_cast<uint64_t>(Settings.MemoryBudgetMegabytes) * MEBIBYTE;
		uint64_t bytes = 0;
		int32_t cells = 0;
		for (const Candidate &candidate : order) {
			Cell &cell = Cells[candidate.Cell];
			if (cells >= Settings.MaximumActiveCells || bytes + cell.Row.Bytes > budget) {
				Current.Refused++;
				continue;
			}
			cell.IsAdmitted = true;
			cells++;
			bytes += cell.Row.Bytes;
		}
	}

	void CellStreamer::Fetches(Store &store, const CellSource *source) {
		const uint64_t tick = store.Time().Tick;
		uint32_t outstanding = 0;
		for (const uint32_t index : Busy) {
			Cell &cell = Cells[index];
			if (cell.Incoming.IsIdle()) continue;
			const bool live = !cell.Roots.empty();
			if (!cell.IsWanted || !cell.IsAdmitted) {
				DropFetch(cell, source);
				if (!live) Step(cell, CellState::Absent);
				continue;
			}
			if (cell.Incoming.Root != Declared[index].Root) {
				// The old answer is to a question nobody asks any more.
				DropFetch(cell, source);
				if (!live) Step(cell, CellState::Absent);
				continue;
			}
			if (cell.Incoming.Request == 0) continue;
			if (source == nullptr) {
				Fail(index, CellFailure::SourceFailed, tick, "there is no content source");
				continue;
			}
			const CellFetch state = source->StateOf(cell.Incoming.Request);
			if (state == CellFetch::Pending) {
				outstanding++;
				continue;
			}
			std::optional<std::vector<std::byte>> bytes;
			if (state == CellFetch::Ready) bytes = source->Take(cell.Incoming.Request);
			if (!bytes || bytes->empty()) {
				(void)source->Take(cell.Incoming.Request);
				source->Cancel(cell.Incoming.Request);
				Fail(index, CellFailure::SourceFailed, tick, "no source delivered it");
				continue;
			}
			cell.Incoming.Request = 0;
			cell.Incoming.Bytes = std::move(*bytes);
			if (!live) Step(cell, CellState::Preparing);
		}

		if (source == nullptr) return;
		const uint64_t staging = static_cast<uint64_t>(Settings.StagingBudgetMegabytes) * MEBIBYTE;
		uint64_t waiting = 0;
		for (const uint32_t index : Busy)
			waiting += Cells[index].Incoming.Bytes.size() +
					   (Cells[index].Incoming.Prepared ? Cells[index].Incoming.Prepared->Bytes : 0);
		for (const world::CellDemand &demand : Wanted) {
			if (outstanding >= Options.MaximumRequests || waiting >= staging) break;
			Cell &cell = Cells[demand.Cell];
			if (!cell.IsAdmitted || !cell.Incoming.IsIdle() || cell.Row.RetryTick > tick) continue;
			const bool live = !cell.Roots.empty();
			if (live && cell.Root == Declared[demand.Cell].Root) continue;
			const std::string_view name = Declared[demand.Cell].Bundle.Text();
			if (!live) Step(cell, CellState::Requested);
			if (!source->Knows(name)) {
				Fail(demand.Cell, CellFailure::UnknownContent, tick, std::string(name));
				continue;
			}
			cell.Incoming.Request = source->Request(name);
			cell.Incoming.Root = Declared[demand.Cell].Root;
			Counted.Requests++;
			if (cell.Row.Attempts != 0) Counted.Retries++;
			outstanding++;
		}
	}

	void CellStreamer::PrepareArrivals(Store &store) {
		struct Arrival {
			uint32_t Cell;
			std::unique_ptr<PreparedCell> Prepared;
			CellFailure Failure = CellFailure::None;
			std::string Error;
		};
		std::vector<Arrival> arrivals;
		for (const uint32_t index : Busy)
			if (!Cells[index].Incoming.Bytes.empty())
				arrivals.push_back({index, std::make_unique<PreparedCell>(), CellFailure::None, {}});
		if (arrivals.empty()) return;
		ENGINE_PROFILE_CAT("game.PrepareCells", core::ProfileCategory::ECS);
		if (!arrivals.empty()) ENGINE_DELTA("game.cells.arrivals.prepare");
		const auto prepare = [&](size_t begin, size_t end) {
			for (size_t at = begin; at < end; at++) {
				Arrival &arrival = arrivals[at];
				arrival.Failure = PrepareCell(
					Cells[arrival.Cell].Incoming.Bytes,
					Declared[arrival.Cell],
					Index.Grid,
					true,
					*arrival.Prepared,
					arrival.Error
				);
			}
		};
		// Parsing one cell is far dearer than waking a worker.
		parallel::Jobs::For(arrivals.size(), 1, prepare, 2);

		const uint64_t budget = static_cast<uint64_t>(Settings.MemoryBudgetMegabytes) * MEBIBYTE;
		for (Arrival &arrival : arrivals) {
			Cell &cell = Cells[arrival.Cell];
			if (arrival.Failure != CellFailure::None) {
				Fail(arrival.Cell, arrival.Failure, store.Time().Tick, arrival.Error);
				continue;
			}
			cell.Incoming.Bytes = {};
			cell.Row.Bytes = arrival.Prepared->Bytes;
			cell.Dirty = true;
			if (cell.Row.Bytes > budget) {
				Fail(arrival.Cell, CellFailure::OverBudget, store.Time().Tick, "larger than MemoryBudget");
				continue;
			}
			cell.Incoming.Prepared = std::move(arrival.Prepared);
			Counted.Prepared++;
			if (cell.Roots.empty()) Step(cell, CellState::Staged);
		}
	}

	void CellStreamer::RemoveCell(Store &store, Cell &cell) {
		for (const Entity root : cell.Roots)
			if (store.Alive(root)) store.DestroyInstance(root);
		if (!cell.Roots.empty()) Lease(cell.Assets, -1);
		cell.Roots.clear();
		cell.Assets.clear();
		cell.Requires.clear();
		cell.Root = {};
		cell.Row.Entities = 0;
		cell.Dirty = true;
		for (const std::string &name : cell.Anchors) {
			Anchored.erase(name);
			const auto [begin, end] = Links.equal_range(name);
			for (auto link = begin; link != end; ++link)
				link->second.Resolved = false;
		}
		cell.Anchors.clear();
	}

	void CellStreamer::Evict(Store &store) {
		const uint64_t tick = store.Time().Tick;
		const uint64_t grace = TicksOf(Settings.GraceSeconds, StepOf(store));
		const uint64_t budget = static_cast<uint64_t>(Settings.MemoryBudgetMegabytes) * MEBIBYTE;

		uint64_t bytes = 0;
		size_t live = 0;
		std::vector<world::EvictionCandidate> candidates;
		for (const uint32_t index : Busy) {
			Cell &cell = Cells[index];
			const bool keep = cell.IsWanted && cell.IsAdmitted;
			// What is about to be published needs its room first.
			if (cell.Incoming.Prepared != nullptr && cell.Roots.empty()) {
				bytes += cell.Row.Bytes;
				live++;
			}
			if (cell.Roots.empty()) continue;
			bytes += cell.Row.Bytes;
			live++;
			if (keep) {
				if (cell.Row.Life.State == CellState::Cooling) {
					Step(cell, CellState::Active);
					Counted.Reactivated++;
				}
				continue;
			}
			if (cell.Row.Life.State == CellState::Active) {
				Step(cell, CellState::Cooling);
				cell.CooledTick = tick;
			}
			const bool speculative = cell.Row.Class == world::CellPriority::Speculative;
			candidates.push_back(
				{index,
				 speculative ? world::EvictionClass::Speculative : world::EvictionClass::Presentation,
				 cell.Row.DemandedTick,
				 cell.Row.Bytes,
				 cell.Row.Bytes}
			);
		}
		world::SortEvictions(candidates);
		int32_t allowed = Settings.ActivationsPerTick;
		std::vector<uint32_t> gone;
		for (const world::EvictionCandidate &candidate : candidates) {
			if (allowed == 0) break;
			const Cell &cell = Cells[candidate.Cell];
			const bool over = bytes > budget || live > static_cast<size_t>(Settings.MaximumActiveCells);
			if (!over && tick < cell.CooledTick + grace) continue;
			gone.push_back(candidate.Cell);
			bytes -= cell.Row.Bytes;
			live--;
			allowed--;
		}
		if (gone.empty()) return;
		std::sort(gone.begin(), gone.end());
		for (const uint32_t index : gone) {
			Cell &cell = Cells[index];
			Step(cell, CellState::Evicting);
			RemoveCell(store, cell);
			Step(cell, CellState::Absent);
			Events.push_back(
				{Index.Cells[index].Coordinate,
				 scene::StreamingEventKind::Deactivated,
				 CellFailure::None,
				 cell.Row.Life.Revision}
			);
		}
		std::erase_if(Links, [&](const auto &link) { return !store.Alive(link.second.Holder); });
	}

	CellFailure CellStreamer::PublishCell(Store &store, uint32_t index, std::string &error) {
		Cell &cell = Cells[index];
		const PreparedCell &prepared = *cell.Incoming.Prepared;
		const CellBundle &bundle = prepared.Bundle;
		std::unordered_map<uint32_t, const assets::CellRoot *> placed;
		for (const assets::CellRoot &root : bundle.Roots)
			placed.emplace(root.Item, &root);

		std::unordered_map<std::string_view, Entity> found;
		std::vector<Entity> parents;
		parents.reserve(prepared.Forest.Roots.size());
		for (const uint32_t item : prepared.Forest.Roots) {
			const std::string_view name = placed.at(item)->Parent;
			const auto [entry, fresh] = found.try_emplace(name, NULL_ENTITY);
			if (fresh) entry->second = FindAuthored(store, name);
			if (entry->second == NULL_ENTITY) {
				error = "its parent '" + std::string(name) + "' is not here";
				return CellFailure::DependencyPending;
			}
			parents.push_back(entry->second);
		}

		std::vector<Entity> roots;
		std::vector<InstanceDocumentIdentity> made;
		if (!RestoreInstanceForest(
				store, prepared.Forest, parents, Options.Role == CellRole::Viewer, error, roots, &made
			))
			return CellFailure::PublicationRefused;
		scene::MoveToWorldOrigin(store, roots, {bundle.Origin[0], bundle.Origin[1], bundle.Origin[2]});
		if (!cell.Roots.empty()) {
			RemoveCell(store, cell);
			Counted.Replaced++;
		}
		const world::CellCoordinate home = Index.Cells[index].Coordinate;
		for (size_t at = 0; at < roots.size(); at++) {
			store.Set(roots[at], scene::CellMember{home});
			const assets::CellRoot &root = *placed.at(prepared.Forest.Roots[at]);
			const world::CellSpan span{
				{root.CoverageMinimum[0], root.CoverageMinimum[1], root.CoverageMinimum[2]},
				{root.CoverageMaximum[0], root.CoverageMaximum[1], root.CoverageMaximum[2]}
			};
			if (span != world::CellSpan{home, home}) store.Set(roots[at], scene::CellCoverage{span});
		}

		std::unordered_map<uint32_t, Entity> items;
		items.reserve(made.size());
		for (const InstanceDocumentIdentity &identity : made)
			items.emplace(identity.LocalId, identity.Instance);
		for (const assets::CellAnchor &anchor : bundle.Anchors) {
			const auto instance = items.find(anchor.Item);
			if (instance == items.end()) continue;
			Anchored[anchor.Name] = instance->second;
			cell.Anchors.push_back(anchor.Name);
		}
		for (const assets::CellReference &reference : bundle.References) {
			const auto holder = items.find(reference.Item);
			if (holder == items.end()) continue;
			Links.emplace(
				reference.Target,
				Link{
					holder->second,
					core::Name(reference.Property),
					reference.Component.empty() ? core::Name{} : core::Name(reference.Component),
					false
				}
			);
		}
		for (const assets::CellAssetDependency &asset : bundle.Assets)
			cell.Assets.emplace_back(asset.Name);
		Lease(cell.Assets, 1);

		cell.Roots = std::move(roots);
		cell.Root = cell.Incoming.Root;
		cell.Row.Entities = static_cast<uint32_t>(cell.Roots.size());
		cell.Row.Bytes = prepared.Bytes;
		cell.Row.Failure = CellFailure::None;
		cell.Row.Attempts = 0;
		cell.Row.RetryTick = 0;
		cell.Dirty = true;
		Counted.Published++;
		cell.Incoming = {};
		return CellFailure::None;
	}

	void CellStreamer::ResolveWaiting(Store &store) {
		for (auto link = Links.begin(); link != Links.end();) {
			const auto next = Links.upper_bound(link->first);
			const bool waiting =
				std::any_of(link, next, [](const auto &entry) { return !entry.second.Resolved; });
			if (waiting) {
				const auto anchor = Anchored.find(link->first);
				const Entity target = anchor != Anchored.end() && store.Alive(anchor->second)
										  ? anchor->second
										  : FindAuthored(store, link->first);
				if (target != NULL_ENTITY) Resolve(store, link->first, target);
			}
			link = next;
		}
	}

	void CellStreamer::Resolve(Store &store, const std::string &target, Entity found) {
		const auto [begin, end] = Links.equal_range(target);
		for (auto link = begin; link != end; ++link) {
			if (link->second.Resolved || !store.Alive(link->second.Holder)) continue;
			std::string error;
			// A reference that does not take is the same as one left out of a file.
			link->second.Resolved = true;
			if (!WriteForestReference(
					store, link->second.Holder, link->second.Property, link->second.Component, found, error
				))
				ENGINE_WARN("streaming: reference to '{}' was not restored, {}", target, error);
		}
	}

	void CellStreamer::Publish(Store &store) {
		std::vector<uint32_t> batch;
		std::vector<uint8_t> chosen;
		for (const world::CellDemand &demand : Wanted) {
			if (batch.size() >= static_cast<size_t>(Settings.ActivationsPerTick)) break;
			if (Cells[demand.Cell].IsAdmitted && Cells[demand.Cell].Incoming.Prepared != nullptr)
				batch.push_back(demand.Cell);
		}
		if (batch.empty()) return;
		ENGINE_PROFILE_CAT("game.PublishCells", core::ProfileCategory::ECS);
		if (!batch.empty()) ENGINE_DELTA("game.cells.arrivals.publish");
		std::sort(batch.begin(), batch.end());

		// A cell waits for the cells it requires, unless they go in beside it.
		const uint64_t tick = store.Time().Tick;
		bool changed = true;
		while (changed) {
			changed = false;
			for (size_t at = 0; at < batch.size(); at++) {
				const uint32_t index = batch[at];
				Cell &cell = Cells[index];
				cell.Requires.clear();
				bool ready = true, possible = true;
				for (const std::string &name : cell.Incoming.Prepared->Bundle.RequiredCells) {
					const auto found = std::lower_bound(Index.Names.begin(), Index.Names.end(), name);
					if (found == Index.Names.end() || *found != name) {
						possible = false;
						break;
					}
					const auto required = static_cast<uint32_t>(found - Index.Names.begin());
					cell.Requires.push_back(required);
					const CellState state = Cells[required].Row.Life.State;
					ready = ready && (state == CellState::Active || state == CellState::Cooling ||
									  std::binary_search(batch.begin(), batch.end(), required));
				}
				if (possible && ready) continue;
				if (!possible)
					Fail(
						index, CellFailure::DependencyFailed, tick, "it requires a cell that is not declared"
					);
				batch.erase(batch.begin() + static_cast<std::ptrdiff_t>(at));
				changed = true;
				break;
			}
		}

		for (const uint32_t index : batch) {
			Cell &cell = Cells[index];
			const bool replaced = !cell.Roots.empty();
			std::vector<uint32_t> required = cell.Requires;
			std::string error;
			if (const CellFailure failure = PublishCell(store, index, error); failure != CellFailure::None) {
				Fail(index, failure, tick, error);
				continue;
			}
			cell.Requires = std::move(required);
			if (replaced) Step(cell, CellState::Cooling);
			Step(cell, CellState::Active);
			Events.push_back(
				{Index.Cells[index].Coordinate,
				 scene::StreamingEventKind::Activated,
				 CellFailure::None,
				 cell.Row.Life.Revision}
			);
		}
		ResolveWaiting(store);
	}

	void CellStreamer::ShowPlaceholders(Store &store, std::span<const world::InterestSource> sources) {
		if (Options.Role != CellRole::Viewer) return;
		const float fade = Settings.PlaceholderFade;
		// The first look is not a change, so nothing fades into a world that has
		// just opened.
		const float step = Standing && fade > 0.0f ? store.Time().Delta / fade : 1.0f;
		Standing = true;
		const auto follow = [step](float &share, bool wanted) {
			share = wanted ? std::min(share + step, 1.0f) : std::max(share - step, 0.0f);
		};
		// Whether a cell is there and stays for longer than one fade.
		const uint64_t last = store.Time().Tick + TicksOf(fade, StepOf(store));
		const uint64_t grace = TicksOf(Settings.GraceSeconds, StepOf(store));
		const auto stays = [&](const Cell &cell) {
			const CellState state = cell.Row.Life.State;
			return state == CellState::Active ||
				   (state == CellState::Cooling && last < cell.CooledTick + grace);
		};

		// What a cell stopped naming goes back to how it was, before anything is
		// shown, because another cell may name it now.
		for (size_t at = 0; at < Cells.size(); at++) {
			Cell &cell = Cells[at];
			if (cell.StandInPart == Declared[at].Placeholder) continue;
			ShowStandIn(store, cell.StandInPart, 0.0f, false);
			cell.StandInPart = Declared[at].Placeholder;
			cell.StandInShown = 0.0f;
			cell.PlaceholderHidden = false;
		}

		for (FarStandIn &far : Far) {
			// One that is gone, or has not come yet, covers nothing.
			if (!store.Alive(far.Instance)) {
				far.Wanted = far.Told = false;
				far.Shown = 0.0f;
				continue;
			}
			// A tenth of the range between coming and going, so standing at the edge
			// does not flicker.
			const float range = Settings.FarPlaceholderRange * (far.Wanted ? 1.0f : 1.1f);
			far.Wanted = !sources.empty() &&
						 std::ranges::none_of(far.Cells, [&](uint32_t cell) { return stays(Cells[cell]); }) &&
						 std::ranges::none_of(sources, [&](const world::InterestSource &source) {
							 return world::DistanceSquaredTo(far.Box, source.Position) < range * range;
						 });
			const float before = far.Shown;
			follow(far.Shown, far.Wanted);
			if (far.Shown == before && far.Told) continue;
			far.Told = true;
			ShowStandIn(store, far.Instance, far.Shown, far.Shown == 0.0f);
		}

		for (size_t at = 0; at < Cells.size(); at++) {
			Cell &cell = Cells[at];
			if (cell.StandInPart == NULL_ENTITY || !store.Alive(cell.StandInPart)) continue;
			const CellState state = cell.Row.Life.State;
			const bool there = state == CellState::Active || state == CellState::Cooling;
			const float far = FarOf[at] == NEVER_FAR ? 0.0f : Far[FarOf[at]].Shown;
			// It comes back over a cell that is about to go, and leaves over one that
			// has arrived. A cell that went at once has it at once, so no moment shows
			// a hole.
			if (!there)
				cell.StandIn = 1.0f;
			else
				follow(cell.StandIn, !stays(cell));
			// The block's proxy is enough over a cell that is still there. Without the
			// cell the two proxies trade places pixel by pixel.
			if (there && far > 0.0f) cell.StandIn = std::min(cell.StandIn, far);
			const float share = far == 0.0f ? cell.StandIn : there || far == 1.0f ? 0.0f : far - 1.0f;
			const bool hidden = there || far == 1.0f;
			if (share == cell.StandInShown && hidden == cell.PlaceholderHidden) continue;
			cell.StandInShown = share;
			cell.PlaceholderHidden = hidden;
			ShowStandIn(store, cell.StandInPart, share, hidden);
		}
	}

	void CellStreamer::WriteRows(Store &store) {
		Current.Cells.fill(0);
		Current.ActiveBytes = 0;
		Current.StagedBytes = 0;
		for (size_t at = 0; at < Cells.size(); at++) {
			Cell &cell = Cells[at];
			Current.Cells[static_cast<size_t>(cell.Row.Life.State)]++;
			if (!cell.Roots.empty()) Current.ActiveBytes += cell.Row.Bytes;
			if (cell.Incoming.Prepared) Current.StagedBytes += cell.Incoming.Prepared->Bytes;
			if (!cell.Dirty) continue;
			cell.Dirty = false;
			store.Set(Index.Rows[at], cell.Row);
		}
		Current.Unresolved = static_cast<uint32_t>(
			std::count_if(Links.begin(), Links.end(), [](const auto &link) { return !link.second.Resolved; })
		);
	}

	// A viewer of another process' world finds out for itself who it plays went in
	// and out of, and which groups it has come to have.
	void CellStreamer::FollowRegions(Store &store) {
		const auto *replica = store.Resource<world::Replica>();
		const auto *local = store.Resource<scene::LocalPlayer>();
		if (replica == nullptr || !replica->Active || local == nullptr || !store.Alive(local->Instance))
			return;
		const scene::StreamingRegions regions = scene::StreamingRegionsOf(store);
		if (regions.Rows.empty() && Passed.empty() && !store.HasResource<scene::RegionVisits>()) return;
		scene::StepRegionVisits(store, regions, local->Instance, Events);
		std::vector<uint32_t> passed;
		if (const auto *passes = store.Get<scene::RegionPasses>(local->Instance))
			for (const uint32_t number : passes->Numbers)
				if (number != 0) passed.push_back(number);
		std::sort(passed.begin(), passed.end());
		const auto say = [&](uint32_t number, scene::StreamingEventKind kind) {
			const scene::StreamingRegions::Row *region = regions.Find(number);
			scene::StreamingEvent event;
			event.Coordinate = world::GroupCell(number);
			event.Kind = kind;
			if (region != nullptr) event.Region = region->Instance;
			Events.push_back(event);
		};
		for (const uint32_t number : passed)
			if (!std::binary_search(Passed.begin(), Passed.end(), number))
				say(number, scene::StreamingEventKind::RegionReady);
		for (const uint32_t number : Passed)
			if (!std::binary_search(passed.begin(), passed.end(), number))
				say(number, scene::StreamingEventKind::RegionLeaving);
		Passed = std::move(passed);
	}

	void CellStreamer::Tick(
		Store &store, const CellSource *source, std::span<const world::InterestSource> sources
	) {
		ENGINE_PROFILE_CAT("game.StreamCells", core::ProfileCategory::ECS);
		Refresh(store, source);
		Events.clear();
		Current.Refused = 0;
		if (!Settings.Enabled) {
			if (!Busy.empty() || Standing) Clear(store, source);
			return;
		}

		const uint64_t tick = store.Time().Tick;
		ENGINE_DELTA("game.cells.demand.resolve");
		std::vector<world::DirectDemand> direct;
		for (size_t at = 0; at < Cells.size(); at++) {
			const auto cell = static_cast<uint32_t>(at);
			if (Index.Cells[at].Policy == world::CellPolicy::AlwaysLoaded) direct.push_back({cell});
			for (const uint32_t required : Cells[at].Requires)
				if (Cells[at].IsWanted)
					direct.push_back(
						{required,
						 world::InterestKind::AlwaysLoaded,
						 Cells[at].Row.Needs,
						 Cells[at].Row.Class,
						 Cells[at].Row.Distance}
					);
		}
		world::AppendReachDemand(Index.Grid, Index.Reaches, sources, WasWanted, tick, direct);
		if (store.Query<const scene::StreamingRegion>().Count() != 0 || !Held.empty()) {
			const scene::StreamingRegions regions = scene::StreamingRegionsOf(store);
			const auto *local = store.Resource<scene::LocalPlayer>();
			Holds.clear();
			scene::AppendRegionHolds(
				store, regions, sources, local == nullptr ? NULL_ENTITY : local->Instance, Held, Holds
			);
			world::AppendHoldDemand(
				regions.Space, Index.ByCoordinate, Index.Cells, Index.Reaches, Holds, direct
			);
		}
		Current.Demand = Resolver.Resolve(
			Index.Grid, Index.ByCoordinate, Index.Cells, sources, direct, WasWanted, tick, Wanted
		);
		Current.Wanted = static_cast<uint32_t>(Wanted.size());

		for (const uint32_t index : Busy) {
			Cells[index].IsWanted = false;
			Cells[index].IsAdmitted = false;
			WasWanted[index] = 0;
		}
		std::vector<uint32_t> before;
		before.swap(Busy);
		for (const world::CellDemand &demand : Wanted) {
			Cell &cell = Cells[demand.Cell];
			cell.IsWanted = true;
			WasWanted[demand.Cell] = 1;
			Busy.push_back(demand.Cell);
			scene::CellResidency &row = cell.Row;
			const bool pinned = HasReason(demand.Reasons, world::InterestKind::AlwaysLoaded) ||
								HasReason(demand.Reasons, world::InterestKind::Script);
			// A distance that moved by centimetres is not news.
			if (row.Demand != demand.Sources || row.Reasons != demand.Reasons || row.Needs != demand.Needs ||
				row.Class != demand.Class || row.Pinned != pinned ||
				std::abs(row.Distance - demand.Distance) >= 1.0f) {
				row.Demand = demand.Sources;
				row.Reasons = demand.Reasons;
				row.Needs = demand.Needs;
				row.Class = demand.Class;
				row.Pinned = pinned;
				row.Distance = demand.Distance;
				cell.Dirty = true;
			}
			row.DemandedTick = tick;
		}
		for (const uint32_t index : before) {
			Cell &cell = Cells[index];
			if (cell.IsWanted) continue;
			if (cell.Row.Demand != 0) {
				cell.Row.Demand = 0;
				cell.Row.Reasons = 0;
				cell.Row.Needs = world::CellNeed::None;
				cell.Row.Pinned = false;
				cell.Dirty = true;
			}
			if (cell.Row.Life.State == CellState::Failed) Step(cell, CellState::Absent);
			if (!cell.Roots.empty() || !cell.Incoming.IsIdle()) Busy.push_back(index);
		}
		std::sort(Busy.begin(), Busy.end());

		if (Options.Role == CellRole::Viewer) {
			FollowRegions(store);
			ObserveMembers(store);
			Admit(store);
			Fetches(store, source);
			PrepareArrivals(store);
			Evict(store);
			Publish(store);
		}
		ShowPlaceholders(store, sources);
		std::stable_sort(Events.begin(), Events.end(), [&](const auto &left, const auto &right) {
			const auto name = [&](const scene::StreamingEvent &event) {
				return Index.ByCoordinate.Find(event.Coordinate).value_or(0);
			};
			return std::tuple(name(left), left.Kind, left.Revision) <
				   std::tuple(name(right), right.Kind, right.Revision);
		});
		WriteRows(store);
		scene::PublishStreamingEvents(store, Events, Current.Refused != 0);
	}

	bool CellStreamer::LoadAll(
		Store &store, const CellSource &source, const std::function<bool()> &pump, std::string &error
	) {
		error.clear();
		const CellPartition *partition = store.Resource<CellPartition>();
		if (partition == nullptr) return true;
		ENGINE_PROFILE_CAT("game.LoadCells", core::ProfileCategory::ECS);
		HasIndex = false;
		Refresh(store, &source);
		std::vector<uint32_t> missing;
		for (size_t at = 0; at < Cells.size(); at++)
			if (Declared[at].IsBaked()) missing.push_back(static_cast<uint32_t>(at));

		// Where each published root stood among its parent's children.
		std::map<uint64_t, std::vector<std::pair<uint32_t, Entity>>> orders;
		const auto refuse = [&](uint32_t index, CellFailure why, const std::string &detail) {
			error = "cell '" + Index.Names[index] + "' failed, " + world::Describe(why) +
					(detail.empty() ? "" : ": " + detail);
			Clear(store, &source);
			return false;
		};

		size_t published = 0;
		const size_t window = std::max<size_t>(1, Options.MaximumRequests);
		while (published < missing.size()) {
			const size_t end = std::min(missing.size(), published + window);
			std::vector<uint32_t> arrived;
			for (size_t at = published; at < end; at++) {
				const uint32_t index = missing[at];
				Cell &cell = Cells[index];
				if (cell.Incoming.IsIdle()) {
					const std::string_view name = Declared[index].Bundle.Text();
					if (!source.Knows(name))
						return refuse(index, CellFailure::UnknownContent, std::string(name));
					cell.Incoming.Request = source.Request(name);
					cell.Incoming.Root = Declared[index].Root;
					Counted.Requests++;
					Step(cell, CellState::Requested);
				}
				if (cell.Incoming.Request == 0) continue;
				const CellFetch state = source.StateOf(cell.Incoming.Request);
				if (state == CellFetch::Pending) continue;
				std::optional<std::vector<std::byte>> bytes = source.Take(cell.Incoming.Request);
				cell.Incoming.Request = 0;
				if (state == CellFetch::Failed || !bytes || bytes->empty())
					return refuse(index, CellFailure::SourceFailed, "no source delivered it");
				cell.Incoming.Bytes = std::move(*bytes);
				Step(cell, CellState::Preparing);
				arrived.push_back(index);
			}

			std::vector<std::unique_ptr<PreparedCell>> prepared(arrived.size());
			std::vector<CellFailure> failures(arrived.size(), CellFailure::None);
			std::vector<std::string> details(arrived.size());
			parallel::Jobs::For(
				arrived.size(),
				1,
				[&](size_t first, size_t last) {
					for (size_t at = first; at < last; at++) {
						prepared[at] = std::make_unique<PreparedCell>();
						const uint32_t index = arrived[at];
						failures[at] = PrepareCell(
							Cells[index].Incoming.Bytes,
							Declared[index],
							Index.Grid,
							Declared[index].Policy == world::CellPolicy::PresentationOnly,
							*prepared[at],
							details[at]
						);
					}
				},
				2
			);
			for (size_t at = 0; at < arrived.size(); at++) {
				if (failures[at] != CellFailure::None) return refuse(arrived[at], failures[at], details[at]);
				for (const assets::CellAssetDependency &asset : prepared[at]->Bundle.Assets) {
					// A bake that knew the catalogue may insist on what it saw.
					if (asset.Class == assets::CellDependencyClass::Simulation &&
						asset.Root != assets::ContentHash{} && !source.Knows(asset.Name))
						return refuse(arrived[at], CellFailure::DependencyFailed, asset.Name);
				}
				Cell &cell = Cells[arrived[at]];
				cell.Incoming.Bytes = {};
				cell.Incoming.Prepared = std::move(prepared[at]);
				Counted.Prepared++;
				Step(cell, CellState::Staged);
			}

			const size_t before = published;
			while (published < missing.size() && Cells[missing[published]].Incoming.Prepared != nullptr) {
				const uint32_t index = missing[published];
				Cell &cell = Cells[index];
				std::unordered_map<uint32_t, uint32_t> order;
				for (const assets::CellRoot &root : cell.Incoming.Prepared->Bundle.Roots)
					order.emplace(root.Item, root.Order);
				const std::vector<uint32_t> items = cell.Incoming.Prepared->Forest.Roots;
				std::string detail;
				if (const CellFailure why = PublishCell(store, index, detail); why != CellFailure::None)
					return refuse(index, why, detail);
				for (size_t at = 0; at < items.size(); at++)
					orders[store.ParentOf(cell.Roots[at]).Id].emplace_back(order[items[at]], cell.Roots[at]);
				Step(cell, CellState::Active);
				published++;
			}
			if (published == before && !pump()) {
				const std::string waiting = Index.Names[missing[published]];
				Clear(store, &source);
				error = "gave up waiting for cell '" + waiting + "'";
				return false;
			}
		}

		for (const PartitionReference &reference : store.Resource<CellPartition>()->References)
			Links.emplace(
				reference.Target, Link{reference.Holder, reference.Property, reference.Component, false}
			);
		ResolveWaiting(store);
		for (const auto &[target, link] : Links)
			if (!link.Resolved)
				ENGINE_WARN(
					"streaming: '{}' names '{}', which is not in this world", link.Property.Text(), target
				);

		// Each parent's children back in the order they were authored in.
		for (auto &[parent, members] : orders) {
			std::stable_sort(members.begin(), members.end(), [](const auto &left, const auto &right) {
				return left.first < right.first;
			});
			std::unordered_set<uint64_t> placed;
			for (const auto &[at, member] : members)
				placed.insert(member.Id);
			std::vector<Entity> kept, local, merged;
			store.EachChild(Entity(parent), [&](Entity child) {
				if (placed.contains(child.Id)) return;
				const bool authored =
					!store.Has<scene::TransientComponent>(child) && !store.Has<ecs::ClientLocal>(child);
				(authored ? kept : local).push_back(child);
			});
			size_t next = 0;
			for (const auto &[at, member] : members) {
				while (merged.size() < at && next < kept.size())
					merged.push_back(kept[next++]);
				merged.push_back(member);
			}
			merged.insert(merged.end(), kept.begin() + static_cast<std::ptrdiff_t>(next), kept.end());
			merged.insert(merged.end(), local.begin(), local.end());
			for (size_t at = merged.size(); at > 1; at--)
				(void)store.PlaceBefore(merged[at - 2], merged[at - 1]);
		}

		// The world is whole from here, and nothing in it is this streamer's to
		// let go.
		store.RemoveResource<CellPartition>();
		for (Cell &cell : Cells) {
			cell.Roots.clear();
			cell.Anchors.clear();
		}
		Links.clear();
		Anchored.clear();
		HasIndex = false;
		Refresh(store, &source);
		WriteRows(store);
		return true;
	}

	void CellStreamer::Clear(Store &store, const CellSource *source) {
		for (Cell &cell : Cells) {
			DropFetch(cell, source);
			RemoveCell(store, cell);
		}
		// Nothing says any more which of them should be seen.
		for (const Cell &cell : Cells)
			ShowStandIn(store, cell.StandInPart, 0.0f, false);
		for (const FarStandIn &far : Far)
			if (far.Told) ShowStandIn(store, far.Instance, 0.0f, false);
		Far.clear();
		FarOf.clear();
		Standing = false;
		Links.clear();
		Anchored.clear();
		Cells.clear();
		Index = {};
		Declared.clear();
		Wanted.clear();
		WasWanted.clear();
		Busy.clear();
		HasIndex = false;
		Current = {};
	}

	void CellStreamer::ForgetFetches() {
		for (Cell &cell : Cells) {
			if (cell.Incoming.Request == 0) continue;
			cell.Incoming = {};
			if (cell.Roots.empty()) Step(cell, CellState::Absent);
		}
	}

	bool CellPatience::Wait(bool heard) {
		constexpr double SILENCE_SECONDS = 60.0;
		const double now = core::Clock::Seconds();
		if (heard || Heard < 0.0) Heard = now;
		if (!heard) std::this_thread::sleep_for(std::chrono::milliseconds(1));
		return now - Heard < SILENCE_SECONDS;
	}

	bool IsStreamedWorld(const Store &store) {
		return store.Resource<CellPartition>() != nullptr || scene::StreamingSettingsOf(store).Enabled;
	}

	bool OpenStreamedWorld(
		Store &store,
		std::string_view place,
		const CellSource *source,
		const std::function<bool()> &pump,
		bool viewersBuildScenery,
		CellOpenReport &report,
		std::string &error
	) {
		error.clear();
		report = {};
		if (store.Resource<CellPartition>() != nullptr) {
			if (source == nullptr) {
				error = "its cells are in bundles and this host has no content source";
				return false;
			}
			CellStreamer loader({.Role = CellRole::Authority, .MaximumRequests = 64, .Retry = {}});
			if (!loader.LoadAll(store, *source, pump, error)) return false;
			report.Loaded = loader.Counters().Published;
		}
		scene::StreamingSettings settings = scene::StreamingSettingsOf(store);
		const Entity service = scene::WorldStreamingServiceOf(store);
		if (!settings.Enabled || service == NULL_ENTITY) return true;
		report.Members = scene::AssignCells(store).Members;

		std::vector<std::pair<Entity, scene::StreamingCellDeclaration>> scenery;
		store.Each<const scene::StreamingCellDeclaration>([&](Entity row,
															  const scene::StreamingCellDeclaration &cell) {
			if (viewersBuildScenery && cell.Policy == world::CellPolicy::PresentationOnly && cell.IsBaked())
				scenery.emplace_back(row, cell);
		});
		std::optional<CellBaker> baker;
		if (!scenery.empty()) baker.emplace(store, place);
		for (auto &[row, cell] : scenery) {
			BakedCell baked;
			std::string why;
			const bool matches = source != nullptr && source->Knows(cell.Bundle.Text()) &&
								 baker->Encode(store, row, baked, why) && baked.Root.Digest == cell.Root;
			if (matches) {
				report.Scenery++;
				continue;
			}
			report.Unmatched++;
			ENGINE_WARN(
				"streaming: scenery bundle '{}' is not what the world holds, so viewers are sent the "
				"cell{}{}",
				cell.Bundle.Text(),
				why.empty() ? "" : ": ",
				why
			);
			cell.Bundle = {};
			cell.Root = {};
			store.Set(row, cell);
		}
		const bool bundles = report.Scenery != 0;
		if (const auto *held = store.Get<scene::StreamingSettings>(service);
			held != nullptr && held->SceneryFromBundles != bundles) {
			scene::StreamingSettings written = *held;
			written.SceneryFromBundles = bundles;
			store.Set(service, written);
		}
		return true;
	}
}
