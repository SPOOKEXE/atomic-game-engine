#include <engine/core/Bytes.hpp>
#include <engine/ecs/SparseSet.hpp>

#include <algorithm>
#include <functional>
#include <new>
#include <stdexcept>
#include <utility>

namespace engine::ecs {

	SparseSet::Seat SparseSet::SeatOf(uint32_t local) {
		if (local < FIRST_PAGE_SIZE) {
			return Seat{0, local};
		}

		// Everything past the small first page is laid out in full pages, so the
		// arithmetic is the old arithmetic with the first page's slots taken off
		// the front.
		const uint32_t beyond = local - FIRST_PAGE_SIZE;
		return Seat{1 + beyond / PAGE_SIZE, beyond % PAGE_SIZE};
	}

	SparseSet::Region &SparseSet::ReachBlock(uint32_t block) {
		std::unique_ptr<Region> &region = Blocks[block];
		if (region == nullptr) region = std::make_unique<Region>(block * BLOCK_INDICES, BLOCK_INDICES);
		return *region;
	}

	bool SparseSet::Split(uint32_t mint) {
		if (mint >= BLOCKS) return false;
		if (!IsSplit()) {
			const size_t pages = SeatOf(BLOCK_INDICES - 1).Page + 1;
			if (Authority.Issued > BLOCK_INDICES || Authority.Pages.size() > pages ||
				Authority.Epoch.size() > pages) {
				return false;
			}
			Blocks.resize(BLOCKS);
			Authority.Owned = BLOCK_INDICES;
		}
		Mint = mint;
		return true;
	}

	std::vector<SparseSet::BlockMark> SparseSet::BlockMarks() const {
		std::vector<BlockMark> marks;
		for (size_t block = 0; block < Blocks.size(); block++) {
			const Region *region = Blocks[block].get();
			// A block that gave its pages back still has epochs to carry.
			if (region != nullptr && !region->Epoch.empty())
				marks.push_back({static_cast<uint32_t>(block), region->Issued});
		}
		return marks;
	}

	size_t SparseSet::IssuedCount() const {
		size_t issued = 0;
		EachRegion([&](const Region &region) { issued += region.Issued; });
		return issued;
	}

	size_t SparseSet::ResidentBytes() const {
		size_t slots = 0;
		EachRegion([&](const Region &region) { slots += CoveredSlots(region); });
		return slots * sizeof(Slot);
	}

	SparseSet::Slot &SparseSet::Reach(uint32_t index) {
		if (RegionAt(index) == nullptr) ReachBlock(index >> BLOCK_BITS);
		Region &region = RegionOf(index);
		const Seat seat = SeatOf(index - region.Base);
		while (region.Pages.size() <= seat.Page) {
			// Sized whole rather than grown, because a half-filled page would
			// have to reallocate and every location pointer handed out of it
			// would dangle.
			const size_t page = region.Pages.size();
			auto fresh = std::make_unique<Slot[]>(SizeOf(page));

			if (page < region.Epoch.size() && region.Epoch[page] != 0) {
				// This page index has existed before and its memory went back.
				// Starting again at zero would let `Allocate` hand out
				// FIRST_GENERATION for an index whose old handles were issued
				// at exactly that, and every one of them would come alive.
				for (Slot &slot : std::span(fresh.get(), SizeOf(page))) {
					slot.Generation = region.Epoch[page];
				}
			}

			// Roll back metadata if publishing the page fails, so Clear never
			// observes a page without its matching live count and epoch.
			region.LiveInPage.push_back(0);
			bool appendedEpoch = false;
			try {
				if (region.Epoch.size() <= page) {
					region.Epoch.push_back(0);
					appendedEpoch = true;
				}
				region.Pages.push_back(std::move(fresh));
			} catch (...) {
				if (appendedEpoch) region.Epoch.pop_back();
				region.LiveInPage.pop_back();
				throw;
			}
		}
		return region.Pages[seat.Page][seat.Offset];
	}

	void SparseSet::RecordEpoch(Region &region, size_t page) {
		uint32_t highest = 0;
		for (const Slot &slot : SlotsOf(region, page)) {
			highest = std::max(highest, slot.Generation);
		}

		// One past, so a recreated slot's generation is strictly greater than
		// anything this page ever handed out.
		region.Epoch[page] = std::max(region.Epoch[page], highest + 1);
	}

	void SparseSet::PushEmergency(Region &region, uint32_t index) noexcept {
		Slot *slot = Peek(index);
		slot->Emergency = true;
		// Archetype points toward the older node; Row points toward the newer.
		slot->Location.Archetype = region.EmergencyHead;
		slot->Location.Row = NO_INDEX;
		if (region.EmergencyHead != NO_INDEX) {
			Peek(region.EmergencyHead)->Location.Row = index;
		} else {
			region.EmergencyTail = index;
		}
		region.EmergencyHead = index;
		++region.EmergencyCount;
	}

	void SparseSet::UnlinkEmergency(Region &region, uint32_t index) noexcept {
		Slot *slot = Peek(index);
		const uint32_t older = slot->Location.Archetype;
		const uint32_t newer = slot->Location.Row;
		if (older != NO_INDEX)
			Peek(older)->Location.Row = newer;
		else
			region.EmergencyTail = newer;
		if (newer != NO_INDEX)
			Peek(newer)->Location.Archetype = older;
		else
			region.EmergencyHead = older;
		slot->Emergency = false;
		slot->Location = EntityLocation{};
		--region.EmergencyCount;
	}

	void SparseSet::ClearEmergency(Region &region) noexcept {
		while (region.EmergencyHead != NO_INDEX)
			UnlinkEmergency(region, region.EmergencyHead);
	}

	void SparseSet::ReleaseEmptyTail(Region &region) {
		size_t keep = region.Pages.size();
		while (keep > 0 && region.LiveInPage[keep - 1] == 0) {
			keep--;
		}
		if (keep == region.Pages.size()) {
			return;
		}

		while (region.Pages.size() > keep) {
			if (region.EmergencyCount != 0) {
				const size_t page = region.Pages.size() - 1;
				const size_t start = page == 0 ? 0 : FIRST_PAGE_SIZE + (page - 1) * PAGE_SIZE;
				for (size_t offset = 0; offset < SizeOf(page); ++offset) {
					if (region.Pages[page][offset].Emergency)
						UnlinkEmergency(region, region.Base + static_cast<uint32_t>(start + offset));
				}
			}
			RecordEpoch(region, region.Pages.size() - 1);
			region.Pages.pop_back();
			region.LiveInPage.pop_back();
		}

		// The released indices stop having been issued, which is what makes the
		// free-list entries naming them stale rather than a leak: `Allocate`
		// discards one when it surfaces and the fresh path hands the index out
		// again in order. Discarding eagerly here would be a pass over the whole
		// free list inside the operation whose value is being O(1).
		region.Issued = std::min(region.Issued, CoveredSlots(region));
		if (region.Pages.empty()) std::vector<uint32_t>().swap(region.FreeList);
	}

	const SparseSet::Slot *SparseSet::Peek(uint32_t index) const {
		const Region *region = RegionAt(index);
		if (region == nullptr) return nullptr;
		const Seat seat = SeatOf(index - region->Base);
		if (seat.Page >= region->Pages.size()) {
			return nullptr;
		}
		return &region->Pages[seat.Page][seat.Offset];
	}

	SparseSet::Slot *SparseSet::Peek(uint32_t index) {
		return const_cast<Slot *>(std::as_const(*this).Peek(index));
	}

	uint32_t SparseSet::Allocate(EntityRange range) {
		Region &region = range == EntityRange::Predicted ? Predicted
						 : Mint == 0					 ? Authority
														 : ReachBlock(Mint);

		uint32_t index = 0;

		bool recycled = false;
		if (region.EmergencyHead != NO_INDEX) {
			index = region.EmergencyHead;
			UnlinkEmergency(region, index);
			recycled = true;
		}
		while (!recycled && !region.FreeList.empty()) {
			// Last in, first out. A spawn-despawn cycle then stays inside one
			// page rather than walking the whole directory, which matters more
			// for the cache than the order does for anything else.
			//
			// Per region, so a freed predicted index comes back predicted. A
			// shared list would hand a predicted slot out as an authoritative
			// one the first time a replica recycled anything, which is the
			// collision the split exists to prevent arriving by the back door.
			const uint32_t candidate = region.FreeList.back();
			region.FreeList.pop_back();

			// An entry naming an index whose page was released is not a free
			// index any more - the high-water mark came back below it, so it is
			// one that has never been issued and the fresh path owns it. Each
			// stale entry is discarded exactly once, which is what keeps the
			// release amortised rather than a purge.
			if (static_cast<size_t>(candidate - region.Base) < region.Issued) {
				index = candidate;
				recycled = true;
				break;
			}
		}

		if (!recycled) {
			if (region.Issued >= region.Owned) {
				// **Refused, never wrapped.** Handing back an index from the
				// other region would put a predicted entity on top of one the
				// authority can mint, which is the failure this whole layout
				// prevents - and it would happen at the one moment nobody is
				// looking. The caller reports it; there is no log here because
				// a directory does not know whose world it is.
				return NO_INDEX;
			}
			index = region.Base + static_cast<uint32_t>(region.Issued);
		}

		Slot &slot = Reach(index);
		if (!recycled) region.Issued++;
		if (slot.Generation == 0) {
			slot.Generation = FIRST_GENERATION;
		}
		slot.Live = true;
		slot.Location = EntityLocation{};

		region.LiveInPage[SeatOf(index - region.Base).Page]++;
		Live_++;
		return index;
	}

	void SparseSet::Free(uint32_t index) {
		// `NO_INDEX` needs no guard here: it is past every page the predicted
		// region will ever hold, so `Peek` finds nothing and the no-op below
		// covers it. `Restore` does need one, because `Reach` would allocate its
		// way there.
		Slot *slot = Peek(index);
		if (slot == nullptr || !slot->Live) {
			// Freeing twice is a no-op rather than an error, because the caller
			// above already refuses a destroy of a dead handle and a second
			// check here would only differ when that one was wrong.
			return;
		}

		slot->Live = false;
		slot->Location = EntityLocation{};

		// The bump is what invalidates every handle already issued for this
		// index. Wrapping is not defended against: at one destroy per tick per
		// entity it takes over two years at 60 Hz to wrap a 32-bit counter, and
		// the defence would cost a branch on every liveness check.
		slot->Generation++;
		if (slot->Generation == 0) {
			slot->Generation = FIRST_GENERATION;
		}

		Region &region = RegionOf(index);
		if (region.EmergencyHead != NO_INDEX) {
			// Later frees remain above the emergency suffix in LIFO order.
			PushEmergency(region, index);
		} else {
			try {
				region.FreeList.push_back(index);
			} catch (const std::bad_alloc &) {
				PushEmergency(region, index);
			} catch (const std::length_error &) {
				PushEmergency(region, index);
			}
		}
		Live_--;

		const size_t page = SeatOf(index - region.Base).Page;
		region.LiveInPage[page]--;
		if (region.LiveInPage[page] == 0) {
			// Only when a page has just emptied, so the scan below and the page
			// release it may do are paid once per page rather than per free.
			ReleaseEmptyTail(region);
		}
	}

	bool SparseSet::Alive(uint32_t index, uint32_t generation) const {
		const Slot *slot = Peek(index);
		return slot != nullptr && slot->Live && slot->Generation == generation;
	}

	bool SparseSet::Live(uint32_t index) const {
		const Slot *slot = Peek(index);
		return slot != nullptr && slot->Live;
	}

	uint32_t SparseSet::Generation(uint32_t index) const {
		const Slot *slot = Peek(index);
		return slot == nullptr ? 0 : slot->Generation;
	}

	const EntityLocation *SparseSet::Locate(uint32_t index) const {
		const Slot *slot = Peek(index);
		if (slot == nullptr || !slot->Live) {
			return nullptr;
		}
		return &slot->Location;
	}

	const EntityLocation *SparseSet::Locate(uint32_t index, uint32_t generation) const {
		const Slot *slot = Peek(index);
		return slot != nullptr && slot->Live && slot->Generation == generation ? &slot->Location : nullptr;
	}

	void SparseSet::Relocate(uint32_t index, EntityLocation location) {
		Slot *slot = Peek(index);
		if (slot == nullptr || !slot->Live) {
			return;
		}
		slot->Location = location;
	}

	void SparseSet::Restore(uint32_t index, uint32_t generation, bool live) {
		if (index == NO_INDEX) {
			// The refusal sentinel is not a slot. A snapshot naming it is
			// corrupt, and reaching for it would allocate the whole predicted
			// region's page list to store one entity nothing can address.
			return;
		}

		RestorePending = true;
		Slot &slot = Reach(index);
		if (slot.Emergency) UnlinkEmergency(RegionOf(index), index);
		slot.Generation = live && generation == 0 ? FIRST_GENERATION : generation;
		slot.Live = live;
		slot.Location = EntityLocation{};
	}

	size_t SparseSet::CoveredSlots(const Region &region) {
		size_t slots = 0;
		for (size_t page = 0; page < region.Pages.size(); page++) {
			slots += SizeOf(page);
		}
		return slots;
	}

	size_t SparseSet::CoveredWith(std::span<const uint32_t> indices) const {
		std::vector<size_t> wanted(IsSplit() ? BLOCKS + 1 : 2, 0);
		for (const uint32_t index : indices) {
			const size_t region = index >= PREDICTED_BASE ? wanted.size() - 1
								  : IsSplit()			  ? index >> BLOCK_BITS
														  : 0;
			const uint32_t base = index >= PREDICTED_BASE ? PREDICTED_BASE
								  : IsSplit()			  ? index / BLOCK_INDICES * BLOCK_INDICES
														  : 0;
			const size_t page = SeatOf(index - base).Page;
			wanted[region] = std::max(wanted[region], FIRST_PAGE_SIZE + page * PAGE_SIZE);
		}
		size_t covered = 0;
		for (size_t at = 0; at < wanted.size(); at++) {
			const Region *region = at + 1 == wanted.size() ? &Predicted
								   : at == 0			   ? &Authority
														   : Blocks[at].get();
			covered += std::max(wanted[at], region == nullptr ? size_t{0} : CoveredSlots(*region));
		}
		return covered;
	}

	void SparseSet::ReserveRebuild(Region &region, size_t issued, std::span<const Adoption> adopted) {
		const size_t reachable = std::min(issued, CoveredSlots(region));
		// Count first so a failed reserve leaves the old emergency and normal
		// lists intact without reserving storage for every live slot.
		size_t freeCount = 0;
		if (!RestorePending && issued >= region.Issued) {
			// Published per-page counts cover all live slots in this range. An
			// extending Adopt can count vacancies without a second slot walk.
			size_t live = 0;
			for (size_t count : region.LiveInPage)
				live += count;
			freeCount = reachable - live;
		} else {
			for (size_t local = 0; local < reachable; ++local) {
				if (!Peek(region.Base + static_cast<uint32_t>(local))->Live) ++freeCount;
			}
		}
		for (const Adoption &each : adopted) {
			if (static_cast<size_t>(each.Index - region.Base) < reachable && !Peek(each.Index)->Live)
				--freeCount;
		}
		region.FreeList.reserve(freeCount);
	}

	size_t SparseSet::RebuildFreeList(Region &region, size_t issued) {
		const size_t reachable = std::min(issued, CoveredSlots(region));
		region.Issued = issued;
		ClearEmergency(region);
		region.FreeList.clear();

		size_t live = 0;

		// Rebuilt here rather than maintained by `Restore`, because a bulk
		// restore is N writes and one pass by design and a per-slot counter
		// update would make it N of each.
		region.LiveInPage.assign(region.Pages.size(), 0);

		// Only as far as the pages actually reach. An index past them has never
		// been touched, so it is neither live nor free-list material and the
		// walk would only skip it - but a high-water mark restored well ahead of
		// the pages (a snapshot saying "this range is full") would make that
		// skip two billion iterations long.
		// Walked downwards so that the free list pops the lowest index first,
		// which keeps a restored world allocating in the same order a fresh one
		// would. Two runs that restore the same snapshot then spawn the same
		// entities agree about which index each got.
		for (size_t local = reachable; local > 0; local--) {
			const uint32_t index = region.Base + static_cast<uint32_t>(local - 1);
			const Slot *slot = Peek(index);
			if (slot == nullptr) {
				continue;
			}
			if (slot->Live) {
				live++;
				region.LiveInPage[SeatOf(static_cast<uint32_t>(local - 1)).Page]++;
			} else {
				region.FreeList.push_back(index);
			}
		}

		return live;
	}

	void SparseSet::FinishRestore(size_t issued, size_t predictedIssued, std::span<const BlockMark> blocks) {
		// The directory holds the blocks it is told of and no other, so what
		// `ReadAllocationState` reads next lines up with what was written.
		for (uint32_t block = 1; block < Blocks.size(); block++) {
			const bool named = std::any_of(blocks.begin(), blocks.end(), [&](const BlockMark &mark) {
				return mark.Block == block;
			});
			if (named)
				ReachBlock(block);
			else
				Blocks[block].reset();
		}
		const auto markOf = [&](const Region &region) -> size_t {
			if (&region == &Authority) return issued;
			if (&region == &Predicted) return predictedIssued;
			for (const BlockMark &mark : blocks)
				if (mark.Block == region.Base >> BLOCK_BITS) return mark.Issued;
			return 0;
		};
		const bool wasPending = RestorePending;
		RestorePending = true;
		try {
			EachRegion([&](Region &region) { ReserveRebuild(region, markOf(region), {}); });
		} catch (...) {
			RestorePending = wasPending;
			throw;
		}
		Live_ = 0;
		EachRegion([&](Region &region) { Live_ += RebuildFreeList(region, markOf(region)); });
		RestorePending = false;
	}

	namespace {
		// Set on a free list's length when the list itself is left out.
		constexpr uint32_t COUNTED_FREE_LIST = uint32_t{1} << 31;
	}

	void SparseSet::WriteAllocationState(core::ByteWriter &writer) const {
		// Released-page entries cannot affect the next allocation. Keep only the
		// reusable entries, in their original stack order.
		const auto reusable = [](const Region &region) {
			return [issued = region.Issued, base = region.Base](uint32_t index) {
				return index - base < issued;
			};
		};
		// The order `RebuildFreeList` leaves, so the reader already has the list.
		const auto rebuilt = [&](const Region &region) {
			if (region.EmergencyCount != 0) return false;
			uint32_t previous = NO_INDEX;
			for (const uint32_t index : region.FreeList) {
				if (!reusable(region)(index)) continue;
				if (index >= previous) return false;
				previous = index;
			}
			return previous != NO_INDEX;
		};
		// Only blocks that `BlockMarks` names, which is what the reader restores.
		const auto eachSaved = [&](const auto &body) {
			EachRegion([&](const Region &region) {
				if (&region == &Authority || &region == &Predicted || !region.Epoch.empty()) body(&region);
			});
		};
		// Reserve before traversing live lists: an allocation handler may mutate
		// the directory. Recount after every possible allocation callback.
		size_t guaranteed = writer.Size();
		for (;;) {
			const size_t limit = writer.Remaining() / sizeof(uint32_t);
			size_t words = 0;
			const auto add = [&](size_t count) { words += std::min(count, limit - words); };
			eachSaved([&](const Region *region) {
				add(2);
				add(region->Epoch.size());
				if (rebuilt(*region)) return;
				add(static_cast<size_t>(
					std::count_if(region->FreeList.begin(), region->FreeList.end(), reusable(*region))
				));
				add(region->EmergencyCount);
			});
			const size_t target = writer.Size() + words * sizeof(uint32_t);
			if (target <= guaranteed) break;
			writer.Reserve(target);
			guaranteed = target;
		}
		eachSaved([&](const Region *region) {
			writer.WriteUInt32(static_cast<uint32_t>(region->Epoch.size()));
			for (uint32_t epoch : region->Epoch) {
				writer.WriteUInt32(epoch);
			}
			const auto count = static_cast<uint32_t>(
				std::count_if(region->FreeList.begin(), region->FreeList.end(), reusable(*region)) +
				region->EmergencyCount
			);
			if (rebuilt(*region)) {
				writer.WriteUInt32(count | COUNTED_FREE_LIST);
				return;
			}
			writer.WriteUInt32(count);
			for (uint32_t index : region->FreeList) {
				if (reusable(*region)(index)) {
					writer.WriteUInt32(index);
				}
			}
			// The serialized stack runs oldest to newest, just like FreeList.
			for (uint32_t index = region->EmergencyTail; index != NO_INDEX; index = Peek(index)->Location.Row)
				writer.WriteUInt32(index);
		});
	}

	bool SparseSet::ReadAllocationState(core::ByteReader &reader, bool counted) {
		struct AllocationState {
			std::vector<uint32_t> Epoch;
			std::vector<uint32_t> FreeList;
		};
		std::vector<Region *> regions;
		EachRegion([&](Region &region) { regions.push_back(&region); });
		std::vector<AllocationState> restored(regions.size());
		for (size_t regionIndex = 0; regionIndex < regions.size(); ++regionIndex) {
			const Region &region = *regions[regionIndex];
			AllocationState &allocation = restored[regionIndex];
			const uint32_t epochCount = reader.ReadUInt32();
			if (reader.Failed() || epochCount > SeatOf(region.Owned - 1).Page + 1 ||
				epochCount < region.Pages.size() || epochCount > reader.Remaining() / sizeof(uint32_t)) {
				return false;
			}
			allocation.Epoch.reserve(epochCount);
			for (uint32_t page = 0; page < epochCount; ++page) {
				allocation.Epoch.push_back(reader.ReadUInt32());
			}

			const uint32_t freeHeader = reader.ReadUInt32();
			const bool listed = !counted || (freeHeader & COUNTED_FREE_LIST) == 0;
			const uint32_t freeCount = listed ? freeHeader : freeHeader & ~COUNTED_FREE_LIST;
			if (reader.Failed() || freeCount != region.FreeList.size() + region.EmergencyCount) return false;
			if (!listed) {
				if (region.EmergencyCount != 0) return false;
				allocation.FreeList = region.FreeList;
				std::sort(allocation.FreeList.begin(), allocation.FreeList.end(), std::greater<>());
				continue;
			}
			if (freeCount > reader.Remaining() / sizeof(uint32_t)) return false;
			allocation.FreeList.reserve(freeCount);
			for (uint32_t free = 0; free < freeCount; ++free) {
				const uint32_t index = reader.ReadUInt32();
				if (RegionAt(index) != &region || index - region.Base >= region.Issued || Live(index)) {
					return false;
				}
				allocation.FreeList.push_back(index);
			}
			std::vector<uint32_t> ordered = allocation.FreeList;
			std::sort(ordered.begin(), ordered.end());
			if (std::adjacent_find(ordered.begin(), ordered.end()) != ordered.end()) {
				return false;
			}
		}
		for (size_t regionIndex = 0; regionIndex < regions.size(); ++regionIndex) {
			Region &region = *regions[regionIndex];
			ClearEmergency(region);
			region.Epoch = std::move(restored[regionIndex].Epoch);
			region.FreeList = std::move(restored[regionIndex].FreeList);
			// Loading replaces this world's allocation history. The unwritten tail
			// must inherit the saved page epoch, not the receiver's previous world.
			const size_t resident = CoveredSlots(region);
			for (size_t local = region.Issued; local < resident; ++local) {
				const Seat seat = SeatOf(static_cast<uint32_t>(local));
				region.Pages[seat.Page][seat.Offset] = Slot{region.Epoch[seat.Page], false, false, {}};
			}
		}
		return true;
	}

	void SparseSet::Adopt(uint32_t index, uint32_t generation) {
		if (index == NO_INDEX) {
			return;
		}
		if (AdoptBirth(index, generation)) return;

		const Adoption one{index, generation};
		AdoptRebuilding({&one, 1});
	}

	bool SparseSet::AdoptBirth(uint32_t index, uint32_t generation) {
		if (RegionAt(index) == nullptr) ReachBlock(index >> BLOCK_BITS);
		Region &region = RegionOf(index);
		const uint32_t local = index - region.Base;
		const auto canonicalFree = [](const Region &candidate) {
			if (candidate.EmergencyCount != 0) return false;
			if (candidate.FreeList.empty()) return true;
			const size_t reachable = std::min(candidate.Issued, CoveredSlots(candidate));
			return candidate.FreeList.front() - candidate.Base < reachable &&
				   std::is_sorted(candidate.FreeList.begin(), candidate.FreeList.end(), std::greater<>());
		};
		// A split directory rebuilds only the region the index is in. Its others
		// may be large, and one client holds a block for each store it hears of.
		const bool alone = IsSplit() && !RestorePending;
		const auto allCanonical = [&] {
			return alone ? canonicalFree(region) : canonicalFree(Authority) && canonicalFree(Predicted);
		};
		// Keep the rebuild's exact free order in the rebuilt regions. Contiguous
		// births then need one slot write, rather than another whole-directory walk.
		if (RestorePending || local != region.Issued || region.Issued > CoveredSlots(region) ||
			!allCanonical())
			return false;
		Slot &slot = Reach(index);
		slot.Generation = generation == 0 ? FIRST_GENERATION : generation;
		slot.Live = true;
		slot.Location = EntityLocation{};
		region.Issued++;
		region.LiveInPage[SeatOf(local).Page]++;
		Live_++;
		return true;
	}

	void SparseSet::AdoptAll(std::span<const Adoption> batch) {
		if (!batch.empty() && batch.back().Index == NO_INDEX) batch = batch.first(batch.size() - 1);
		// Leading births that only extend their region take one slot write
		// each, as `Adopt` gives them; the rest rebuild once together.
		size_t born = 0;
		while (born < batch.size() && AdoptBirth(batch[born].Index, batch[born].Generation))
			born++;
		AdoptRebuilding(batch.subspan(born));
	}

	void SparseSet::AdoptRebuilding(std::span<const Adoption> batch) {
		if (batch.empty()) return;

		// One region to rebuild, with the part of the batch that lands in it.
		// Only that part moves its high-water mark. Taking the maximum against
		// *another* region's index would say a store had issued two billion
		// authoritative indices the moment it adopted one predicted one.
		struct Rebuilt {
			Region *Target;
			std::span<const Adoption> Batch;
			size_t Issued;
			size_t Pages;
			size_t Epochs;
		};
		std::vector<Rebuilt> rebuilt;
		for (size_t at = 0; at < batch.size();) {
			if (RegionAt(batch[at].Index) == nullptr) ReachBlock(batch[at].Index >> BLOCK_BITS);
			Region &region = RegionOf(batch[at].Index);
			size_t end = at + 1;
			while (end < batch.size() && RegionAt(batch[end].Index) == &region)
				end++;
			const size_t reached = static_cast<size_t>(batch[end - 1].Index - region.Base) + 1;
			rebuilt.push_back(
				{&region,
				 batch.subspan(at, end - at),
				 std::max(region.Issued, reached),
				 region.Pages.size(),
				 region.Epoch.size()}
			);
			at = end;
		}
		// A split directory rebuilds only the regions the batch is in. Its others
		// may be large, and one client holds a block for each store it hears of.
		const bool alone = IsSplit() && !RestorePending;
		if (!alone) {
			const size_t reached = rebuilt.size();
			EachRegion([&](Region &region) {
				const auto same = [&](const Rebuilt &each) { return each.Target == &region; };
				if (std::none_of(rebuilt.begin(), rebuilt.begin() + static_cast<ptrdiff_t>(reached), same))
					rebuilt.push_back({&region, {}, region.Issued, region.Pages.size(), region.Epoch.size()});
			});
		}

		// Reaching a sparse index may add pages. Roll those back if reserving
		// a rebuilt list fails before the adopted slots are published.
		try {
			for (const Rebuilt &each : rebuilt)
				if (!each.Batch.empty()) (void)Reach(each.Batch.back().Index);
			for (const Rebuilt &each : rebuilt)
				ReserveRebuild(*each.Target, each.Issued, each.Batch);
		} catch (...) {
			for (const Rebuilt &each : rebuilt) {
				while (each.Target->Pages.size() > each.Pages) {
					each.Target->Pages.pop_back();
					each.Target->LiveInPage.pop_back();
				}
				each.Target->Epoch.resize(each.Epochs);
			}
			throw;
		}
		for (const Adoption &each : batch)
			Restore(each.Index, each.Generation, true);
		size_t live = 0;
		size_t before = 0;
		for (const Rebuilt &each : rebuilt) {
			for (const uint32_t count : each.Target->LiveInPage)
				before += count;
			live += RebuildFreeList(*each.Target, each.Issued);
		}
		Live_ = alone ? Live_ - before + live : live;
		RestorePending = false;
	}

	uint32_t SparseSet::NextUnissuedGeneration() const {
		uint32_t next = FIRST_GENERATION;
		EachRegion([&](const Region &region) {
			// A live slot has issued its generation and a dead one is already
			// one past what it issued, so one past either is never too low.
			for (size_t page = 0; page < region.Pages.size(); page++) {
				for (const Slot &slot : SlotsOf(region, page)) {
					next = std::max(next, slot.Generation + 1);
				}
			}
			for (uint32_t epoch : region.Epoch) {
				next = std::max(next, epoch);
			}
		});
		return next;
	}

	void SparseSet::Succeed(uint32_t floor, size_t authorityPages, size_t predictedPages) {
		EachRegion([&](Region &region) {
			const size_t pages = &region == &Authority	 ? authorityPages
								 : &region == &Predicted ? predictedPages
														 : 0;
			// Epochs cover pages this directory has not made yet, which is where
			// a fresh allocation past the high-water mark would otherwise start
			// at `FIRST_GENERATION`.
			if (region.Epoch.size() < pages) region.Epoch.resize(pages, 0);
			for (uint32_t &epoch : region.Epoch) {
				epoch = std::max(epoch, floor);
			}
			for (size_t page = 0; page < region.Pages.size(); page++) {
				for (Slot &slot : SlotsOf(region, page)) {
					if (!slot.Live) slot.Generation = std::max(slot.Generation, floor);
				}
			}
		});
	}

	void SparseSet::Clear() {
		EachRegion([&](Region &region) {
			ClearEmergency(region);
			region.FreeList.clear();

			for (size_t page = 0; page < region.Pages.size(); page++) {
				for (Slot &slot : SlotsOf(region, page)) {
					if (slot.Live) {
						// Advanced rather than reset, so a handle taken before
						// the clear does not come back to life against a
						// reissued index.
						slot.Generation++;
						if (slot.Generation == 0) {
							slot.Generation = FIRST_GENERATION;
						}
					}
					slot.Live = false;
					slot.Emergency = false;
					slot.Location = EntityLocation{};
				}
			}

			// Every page goes back, not only the tail: a cleared world holds
			// nothing, and holding its directory would be the same leak wearing
			// the word "reuse". The epochs are what survive, so the generations
			// this clear just advanced stay spent.
			region.LiveInPage.assign(region.Pages.size(), 0);
			ReleaseEmptyTail(region);
			region.Issued = 0;
		});

		Live_ = 0;
		RestorePending = false;
	}
} // namespace engine::ecs
