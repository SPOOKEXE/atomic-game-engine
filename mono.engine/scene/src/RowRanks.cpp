#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/RowFacts.hpp>
#include <engine/scene/RowRanks.hpp>

#include <algorithm>
#include <bit>
#include <numeric>
#include <tuple>

namespace engine::scene {
	namespace {
		// Looks that go from value to value leave a number behind each time. So many more than
		// there are rows are kept.
		constexpr size_t LEFT_LOOKS = 4096;
	}

	bool RowRanks::Before(const Key &left, uint32_t leftRow, const Key &right, uint32_t rightRow) const {
		return std::tie(left.Number, left.Source, left.Variant, leftRow) <
			   std::tie(right.Number, right.Source, right.Variant, rightRow);
	}

	void RowRanks::Read(
		std::span<const DrawInstance> rows,
		uint64_t promise,
		uint64_t from,
		std::span<const uint32_t> written,
		const RowFacts *facts
	) {
		const bool same = promise != 0 && promise == Promise && rows.size() == Keys.size();
		const bool told = !same && promise != 0 && from != 0 && from == Promise;
		Promise = promise;
		if (same) return;
		ENGINE_PROFILE_CAT("rank rows", core::ProfileCategory::Render);
		const bool known = facts != nullptr && facts->Count() == rows.size();
		const size_t had = Keys.size();
		Written.clear();
		Fresh.clear();
		const auto ask = [&](uint32_t row, uint64_t look) {
			const DrawInstance &now = rows[row];
			if (row < had && Keys[row].Look == look && Keys[row].Source == now.Source &&
				Keys[row].Variant == now.Variant)
				return;
			const auto next = static_cast<uint32_t>(Numbers.size());
			Written.push_back(row);
			Fresh.push_back({now.Source, now.Variant, look, Numbers.try_emplace(look, next).first->second});
		};
		if (told) {
			for (const uint32_t row : written)
				if (row < rows.size())
					ask(row, known ? facts->LookBesideValuesOf(row) : LookBesideValues(rows[row]));
			// One may be listed twice.
			if (!std::ranges::is_sorted(Written)) {
				std::vector<std::pair<uint32_t, Key>> sorted;
				for (size_t at = 0; at < Written.size(); at++)
					sorted.emplace_back(Written[at], Fresh[at]);
				std::ranges::sort(sorted, {}, &std::pair<uint32_t, Key>::first);
				for (size_t at = 0; at < sorted.size(); at++)
					std::tie(Written[at], Fresh[at]) = sorted[at];
			}
			size_t kept = 0;
			for (size_t at = 0; at < Written.size(); at++) {
				if (kept > 0 && Written[kept - 1] == Written[at]) continue;
				Written[kept] = Written[at];
				Fresh[kept++] = Fresh[at];
			}
			Written.resize(kept);
			Fresh.resize(kept);
		} else {
			constexpr size_t GRAIN = 2048;
			if (!known) {
				Looks.resize(rows.size());
				parallel::Jobs::For(
					rows.size(),
					GRAIN,
					[&](size_t begin, size_t end) {
						for (size_t at = begin; at < end; at++)
							Looks[at] = LookBesideValues(rows[at]);
					},
					2 * GRAIN
				);
			}
			for (uint32_t row = 0; row < rows.size(); row++)
				ask(row, known ? facts->LookBesideValuesOf(row) : Looks[row]);
		}
		ENGINE_DELTA_ROWS("scene.rows.rank", told ? written.size() : rows.size(), Written.size());
		if (Written.empty() && rows.size() == had) return;

		// Past a share of them it is no more work to rank all.
		constexpr size_t SHARE = 8;
		if (Written.size() * SHARE <= rows.size() && had != 0 && Numbers.size() <= rows.size() + LEFT_LOOKS) {
			Patch(rows.size());
			return;
		}
		Keys.resize(rows.size());
		for (size_t at = 0; at < Written.size(); at++)
			Keys[Written[at]] = Fresh[at];
		SortAll();
	}

	void RowRanks::SortAll() {
		// Looks that no row has any more go once there are too many, and not before: one that comes
		// back is to have the number it had. The others keep their order, which is all that their
		// numbers say.
		if (Numbers.size() > Keys.size() + LEFT_LOOKS) {
			std::vector<uint32_t> numbers(Numbers.size(), 0);
			for (const Key &key : Keys)
				numbers[key.Number] = 1;
			uint32_t next = 0;
			for (uint32_t &number : numbers)
				number = number != 0 ? next++ : UINT32_MAX;
			if (next != Numbers.size()) {
				std::erase_if(Numbers, [&](const auto &look) { return numbers[look.second] == UINT32_MAX; });
				for (auto &[look, number] : Numbers)
					number = numbers[number];
				for (Key &key : Keys)
					key.Number = numbers[key.Number];
			}
		}
		Order.resize(Keys.size());
		std::iota(Order.begin(), Order.end(), 0u);
		std::ranges::sort(Order, [this](uint32_t left, uint32_t right) {
			return Before(Keys[left], left, Keys[right], right);
		});
		Ranks.resize(Keys.size());
		for (uint32_t rank = 0; rank < Order.size(); rank++)
			Ranks[Order[rank]] = rank;
	}

	void RowRanks::Patch(size_t count) {
		const size_t had = Keys.size();
		// The ranks that are left, and where the new ones go among the old.
		static thread_local std::vector<uint32_t> gone;
		static thread_local std::vector<std::pair<uint32_t, uint32_t>> came;
		gone.clear();
		came.clear();
		for (const uint32_t row : Written)
			if (row < had) gone.push_back(Ranks[row]);
		for (size_t row = count; row < had; row++)
			gone.push_back(Ranks[row]);
		std::ranges::sort(gone);
		std::vector<uint32_t> &entries = Next;
		entries.resize(Written.size());
		std::iota(entries.begin(), entries.end(), 0u);
		std::ranges::sort(entries, [this](uint32_t left, uint32_t right) {
			return Before(Fresh[left], Written[left], Fresh[right], Written[right]);
		});
		for (const uint32_t entry : entries) {
			const auto place = std::ranges::partition_point(Order, [&](uint32_t row) {
				return Before(Keys[row], row, Fresh[entry], Written[entry]);
			});
			came.emplace_back(static_cast<uint32_t>(place - Order.begin()), Written[entry]);
		}

		const auto first = static_cast<uint32_t>(std::min(
			gone.empty() ? had : size_t(gone.front()), came.empty() ? had : size_t(came.front().first)
		));
		Next.clear();
		Next.reserve(count);
		size_t left = 0, joined = 0;
		uint32_t at = first;
		while (left < gone.size() || joined < came.size()) {
			const bool leaves =
				joined == came.size() || (left < gone.size() && gone[left] < came[joined].first);
			const uint32_t until = leaves ? gone[left] : came[joined].first;
			Next.insert(Next.end(), Order.begin() + at, Order.begin() + until);
			at = until;
			if (leaves) {
				at++;
				left++;
			} else
				Next.push_back(came[joined++].second);
		}
		// Behind the last of them all have the rank they had, unless there are more or fewer now.
		if (count != had) {
			Next.insert(Next.end(), Order.begin() + at, Order.end());
			at = static_cast<uint32_t>(had);
		}
		Order.resize(count);
		std::ranges::copy(Next, Order.begin() + first);
		Keys.resize(count);
		for (size_t entry = 0; entry < Written.size(); entry++)
			Keys[Written[entry]] = Fresh[entry];
		Ranks.resize(count);
		for (uint32_t rank = first; rank < first + Next.size(); rank++)
			Ranks[Order[rank]] = rank;
	}

	void RowRanks::Sort(std::span<uint32_t> rows) const {
		const auto known = static_cast<uint32_t>(Keys.size());
		// A mark for each rank, and one walk over all of them.
		Marks.assign(known / 64 + 1, 0);
		size_t strange = rows.size();
		for (size_t at = 0; at < strange;) {
			if (rows[at] >= known) {
				std::swap(rows[at], rows[--strange]);
				continue;
			}
			const uint32_t rank = Ranks[rows[at++]];
			Marks[rank / 64] |= uint64_t(1) << (rank % 64);
		}
		uint32_t *next = rows.data();
		for (size_t word = 0; word < Marks.size(); word++)
			for (uint64_t left = Marks[word]; left != 0; left &= left - 1)
				*next++ = Order[word * 64 + static_cast<size_t>(std::countr_zero(left))];
	}
}
