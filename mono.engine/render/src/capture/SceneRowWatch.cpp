#include "capture/SceneRowWatch.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <type_traits>

namespace engine::render {
	namespace {
		constexpr size_t RANGE_ROWS = 1024;
		constexpr size_t PARALLEL_RANGES = 4;

		// Where a row is and how big: the head of it that a moving thing changes.
		constexpr size_t PLACE_BYTES = sizeof(core::CFrame) + sizeof(core::Vector3);
		static_assert(std::is_trivially_copyable_v<scene::DrawInstance>);
		static_assert(offsetof(scene::DrawInstance, Frame) == 0);
		static_assert(offsetof(scene::DrawInstance, HalfExtent) == sizeof(core::CFrame));
		static_assert(offsetof(scene::DrawInstance, Tint) == PLACE_BYTES);
		// The values an authored shader reads, which scripts change from frame to frame.
		constexpr size_t VALUES = offsetof(scene::DrawInstance, MaterialParameters);
		constexpr size_t VALUES_END = VALUES + sizeof(scene::DrawInstance::MaterialParameters);
		static_assert(VALUES > PLACE_BYTES);

		// Whether two rows are the same in all but their places and those values.
		bool SameButValues(const std::byte *left, const std::byte *right) {
			return std::memcmp(left + PLACE_BYTES, right + PLACE_BYTES, VALUES - PLACE_BYTES) == 0 &&
				   std::memcmp(
					   left + VALUES_END, right + VALUES_END, sizeof(scene::DrawInstance) - VALUES_END
				   ) == 0;
		}

		constexpr uint32_t NOWHERE = UINT32_MAX;
		// How many rows ahead the same thing is looked for, from the next one on.
		constexpr size_t AHEAD = 512;
		// How often it may not be found, and how many rows may come and go, until a list is
		// called a new one.
		constexpr size_t MOST_LOST = 32;
		constexpr size_t MOST_TOLD = 4096;
		// So few rows are told by their places, without matching the lists.
		constexpr size_t FEW = 64;

		// Whether two rows draw the same thing, whatever it looks like.
		bool SameThing(const scene::DrawInstance &left, const scene::DrawInstance &right) {
			return left.Source == right.Source && left.Variant == right.Variant &&
				   left.SourceWorld == right.SourceWorld;
		}
	}

	bool SceneRowWatch::Busy(size_t changed, size_t rows) {
		return changed * BUSY_SHARE > rows && rows >= RANGE_ROWS;
	}

	bool SceneRowWatch::OrderIsOld(bool valued) {
		if (OrderAge == 0 && !valued) return false;
		if (++OrderAge < ORDER_FRAMES) return false;
		OrderAge = 0;
		return true;
	}

	bool SceneRowWatch::Pair(std::span<const scene::DrawInstance> rows) {
		ENGINE_PROFILE_CAT("pair scene rows", core::ProfileCategory::Render);
		ENGINE_DELTA("render.rows.pair");
		const std::span<const scene::DrawInstance> last = Last;
		Pairs.resize(rows.size());
		RowsGone.clear();
		size_t from = 0, to = 0, lastEnd = last.size(), end = rows.size();
		// One stretch that came or went is found by this alone, however long it is.
		while (lastEnd > 0 && end > 0 && SameThing(last[lastEnd - 1], rows[end - 1]))
			Pairs[--end] = uint32_t(--lastEnd);
		size_t told = 0, lost = 0;
		const auto leave = [&](size_t gone, size_t came) {
			told += gone + came;
			if (told > MOST_TOLD) return false;
			RowsGone.insert(RowsGone.end(), last.begin() + from, last.begin() + from + gone);
			std::fill_n(Pairs.begin() + to, came, NOWHERE);
			from += gone;
			to += came;
			return true;
		};
		while (from < lastEnd && to < end) {
			if (SameThing(last[from], rows[to])) {
				Pairs[to++] = uint32_t(from++);
				continue;
			}
			// The store fills the place of a row that goes with its last one, so mostly one is
			// another here and the next ones are the same.
			size_t gone = 0, came = 0;
			for (size_t step = 1; step <= AHEAD && gone + came == 0; ++step) {
				const bool more = from + step < lastEnd, moreNew = to + step < end;
				if (more && SameThing(last[from + step], rows[to]))
					gone = step;
				else if (moreNew && SameThing(last[from], rows[to + step]))
					came = step;
				else if (more && moreNew && SameThing(last[from + step], rows[to + step]))
					gone = came = step;
			}
			if (gone + came == 0) {
				if (++lost > MOST_LOST) return false;
				gone = came = 1;
			}
			if (!leave(gone, came)) return false;
		}
		return leave(lastEnd - from, end - to);
	}

	bool SceneRowWatch::Match(std::span<const scene::DrawInstance> rows) {
		if (!Pair(rows)) return false;
		const size_t ranges = (rows.size() + RANGE_ROWS - 1) / RANGE_ROWS;
		if (Ranges.size() < ranges) Ranges.resize(ranges);
		parallel::Jobs::For(
			ranges,
			1,
			[&](size_t firstRange, size_t endRange) {
				for (size_t at = firstRange; at < endRange; at++) {
					Range &range = Ranges[at];
					range.Changed.clear();
					range.Before.clear();
					const size_t end = std::min(rows.size(), (at + 1) * RANGE_ROWS);
					for (size_t index = at * RANGE_ROWS; index < end; index++) {
						const uint32_t pair = Pairs[index];
						if (pair != NOWHERE) {
							if (std::memcmp(&Last[pair], &rows[index], sizeof(scene::DrawInstance)) == 0)
								continue;
							range.Before.push_back(Last[pair]);
						}
						range.Changed.push_back(static_cast<uint32_t>(index));
					}
				}
			},
			PARALLEL_RANGES
		);
		RowsCame.clear();
		for (const Range &range : std::span(Ranges).first(ranges)) {
			RowsCame.insert(RowsCame.end(), range.Changed.begin(), range.Changed.end());
			RowsGone.insert(RowsGone.end(), range.Before.begin(), range.Before.end());
		}
		Result.Told = true;
		Result.Came = RowsCame;
		Result.Gone = RowsGone;
		return true;
	}

	void SceneRowWatch::Forget() {
		Ready = false;
		PromisedRows = nullptr;
		PromisedCount = 0;
		PromisedRevision = 0;
		Resting = 0;
	}

	void SceneRowWatch::CompareRow(const scene::DrawInstance &now, size_t index, bool tell, Range &range) {
		scene::DrawInstance &before = Last.data()[index];
		const auto *const old = reinterpret_cast<const std::byte *>(&before);
		const auto *const fresh = reinterpret_cast<const std::byte *>(&now);
		if (std::memcmp(old, fresh, sizeof(scene::DrawInstance)) == 0) return;
		if (std::memcmp(old + PLACE_BYTES, fresh + PLACE_BYTES, sizeof(scene::DrawInstance) - PLACE_BYTES) !=
			0) {
			range.PlacedOnly = false;
			range.OrderStands = range.OrderStands && SameButValues(old, fresh);
		}
		if (tell)
			range.Swapped = range.Swapped || !SameThing(before, now);
		else
			before = now;
		range.Changed.push_back(static_cast<uint32_t>(index));
	}

	bool SceneRowWatch::OnlyThese(std::span<const scene::DrawInstance> rows) const {
		size_t next = 0;
		for (size_t index = 0; index < rows.size(); index++) {
			if (next < ChangedRows.size() && ChangedRows[next] == index)
				next++;
			else if (std::memcmp(&Last[index], &rows[index], sizeof(scene::DrawInstance)) != 0)
				return false;
		}
		return true;
	}

	const SceneRowWatch::Changes &SceneRowWatch::Observe(
		std::span<const scene::DrawInstance> rows, uint64_t revision, bool tell, const WrittenRows *written
	) {
		ENGINE_PROFILE_CAT("watch scene rows", core::ProfileCategory::Render);
		Result = {};
		Result.Sequence = ++Sequence;
		const bool samePromise = revision != 0 && revision == PromisedRevision &&
								 rows.data() == PromisedRows && rows.size() == PromisedCount;
		Result.OnlyMoved = written != nullptr && written->Moved && written->TellsLooks(revision) &&
						   written->Listed().empty() && written->From == PromisedRevision &&
						   rows.size() == PromisedCount;
		if (rows.size() > MAXIMUM_ROWS) {
			Forget();
			Last = {};
			PromisedRows = rows.data();
			PromisedCount = rows.size();
			PromisedRevision = revision;
			Result.Known = Result.Told = samePromise;
			return Result;
		}
		const bool listed =
			written != nullptr && written->Tells(revision) && written->From == PromisedRevision;
		PromisedRows = rows.data();
		PromisedCount = rows.size();
		PromisedRevision = revision;
		// A promise holds whether or not there is anything to compare with.
		Result.Known = Result.Told = samePromise;
		if (Resting > 0) {
			// Nothing is kept meanwhile, so the frame after the rest can only be a new start.
			--Resting;
			Ready = false;
			return Result;
		}

		const bool comparable = Ready && Last.size() == rows.size();
		if (comparable && samePromise) {
			Result.OrderStands = !OrderIsOld(false);
			return Result;
		}

		// What was is needed until all is told.
		if (tell && Ready && !comparable) (void)Match(rows);
		Last.resize(rows.size());
		const auto begins = [](Range &range) {
			range.Changed.clear();
			range.PlacedOnly = true;
			range.OrderStands = true;
			range.Swapped = false;
		};
		size_t ranges = (rows.size() + RANGE_ROWS - 1) / RANGE_ROWS;
		if (Ranges.size() < ranges) Ranges.resize(ranges);
		const scene::DrawInstance *const now = rows.data();
		scene::DrawInstance *const before = Last.data();
		size_t looked = rows.size();
		if (comparable && listed) {
			Listed.assign(written->Listed().begin(), written->Listed().end());
			std::sort(Listed.begin(), Listed.end());
			Listed.erase(std::unique(Listed.begin(), Listed.end()), Listed.end());
			looked = Listed.size();
			ranges = std::min<size_t>(ranges, 1);
			for (Range &range : std::span(Ranges).first(ranges)) {
				begins(range);
				for (const uint32_t index : Listed)
					if (index < rows.size()) CompareRow(now[index], index, tell, range);
			}
		} else {
			parallel::Jobs::For(
				ranges,
				1,
				[&](size_t firstRange, size_t endRange) {
					for (size_t at = firstRange; at < endRange; at++) {
						Range &range = Ranges[at];
						begins(range);
						const size_t begin = at * RANGE_ROWS;
						const size_t end = std::min(rows.size(), begin + RANGE_ROWS);
						if (!comparable) {
							std::memcpy(
								before + begin, now + begin, (end - begin) * sizeof(scene::DrawInstance)
							);
							continue;
						}
						for (size_t index = begin; index < end; index++)
							CompareRow(now[index], index, tell, range);
					}
				},
				PARALLEL_RANGES
			);
		}
		Ready = true;
		if (!comparable) {
			if (Result.Told && Busy(Result.Came.size(), rows.size())) {
				Resting = REST_FRAMES;
				Ready = false;
			}
			return Result;
		}

		ChangedRows.clear();
		bool swapped = false;
		for (const Range &range : std::span(Ranges).first(ranges)) {
			ChangedRows.insert(ChangedRows.end(), range.Changed.begin(), range.Changed.end());
			Result.PlacedOnly = Result.PlacedOnly && range.PlacedOnly;
			Result.OrderStands = Result.OrderStands && range.OrderStands;
			swapped = swapped || range.Swapped;
		}
		ENGINE_DELTA_ROWS("render.rows.watch", looked, ChangedRows.size());
#ifndef NDEBUG
		if (looked != rows.size() && !OnlyThese(rows)) {
			ENGINE_ERROR("render: a draw list was written where its `WrittenRows` do not say so");
			Forget();
			return Observe(rows, revision, tell);
		}
#endif
		// An order made anew for another reason knows of all values.
		if (!Result.OrderStands)
			OrderAge = 0;
		else if (OrderIsOld(!Result.PlacedOnly))
			Result.OrderStands = false;
		Result.Known = true;
		Result.Rows = ChangedRows;
		// As many came as went, and all between the two is in another place now.
		const bool matched = swapped && ChangedRows.size() > FEW && Match(rows);
		if (tell) TakeUp(rows, !matched);
		if (Busy(matched ? RowsCame.size() : ChangedRows.size(), rows.size())) {
			Resting = REST_FRAMES;
			Ready = false;
		}
		return Result;
	}

	void SceneRowWatch::TakeUp(std::span<const scene::DrawInstance> rows, bool tell) {
		if (tell) {
			RowsGone.resize(ChangedRows.size());
			Result.Told = true;
			Result.Came = ChangedRows;
			Result.Gone = RowsGone;
		}
		parallel::Jobs::For(
			ChangedRows.size(),
			RANGE_ROWS,
			[&](size_t first, size_t end) {
				for (size_t at = first; at < end; at++) {
					const uint32_t index = ChangedRows[at];
					if (tell) RowsGone[at] = Last[index];
					Last[index] = rows[index];
				}
			},
			PARALLEL_RANGES * RANGE_ROWS
		);
	}
}
