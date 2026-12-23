#include "RowMatcher.hpp"

#include <algorithm>
#include <bit>
#include <utility>

namespace engine::render {
	size_t RowMatcher::Hash::operator()(const RowKey &key) const {
		uint64_t hash = key.Source * 0x9E3779B97F4A7C15ull;
		hash = (std::rotl(hash, 29) ^ key.Variant) * 0xBF58476D1CE4E5B9ull;
		hash = (std::rotl(hash, 31) ^ (uint64_t(key.World) << 32 | key.Occurrence)) * 0x94D049BB133111EBull;
		return size_t(hash ^ hash >> 32);
	}

	bool RowMatcher::Match(std::vector<RowKey> &&keys) {
		Lost.clear();
		const size_t both = std::min(keys.size(), Keys.size());
		const size_t head = size_t(
			std::mismatch(keys.begin(), keys.begin() + ptrdiff_t(both), Keys.begin()).first - keys.begin()
		);
		if (head == keys.size() && head == Keys.size()) return false;
		const size_t tail = size_t(
			std::mismatch(keys.rbegin(), keys.rbegin() + ptrdiff_t(both - head), Keys.rbegin()).first -
			keys.rbegin()
		);
		if (Repeats || !Number(keys, head, tail, false)) Number(keys, 0, 0, true);
		Keys = std::move(keys);
		return true;
	}

	bool RowMatcher::Number(const std::vector<RowKey> &keys, size_t head, size_t tail, bool whole) {
		const size_t before = Keys.size() - tail, now = keys.size() - tail;
		const auto stays = [&](size_t row) {
			return !whole && row < before && row < now && keys[row] == Keys[row];
		};
		// A key that is new and one that was here both have their entry; only a row
		// that lost its place may be found again.
		for (size_t row = head; row < before; ++row)
			if (!stays(row)) Held[Numbers[row]].Loose = true;

		std::vector<uint32_t> numbers(keys.size());
		std::copy_n(Numbers.begin(), head, numbers.begin());
		std::copy_n(Numbers.begin() + ptrdiff_t(before), tail, numbers.begin() + ptrdiff_t(now));
		std::unordered_map<RowKey, uint32_t, Hash> repeats;
		if (whole) {
			Repeats = false;
			repeats.reserve(keys.size());
		}
		for (size_t row = head; row < now; ++row) {
			if (stays(row)) {
				numbers[row] = Numbers[row];
				continue;
			}
			RowKey key = keys[row];
			if (whole) key.Occurrence = repeats[key]++;
			Repeats = Repeats || key.Occurrence > 0;
			const auto [found, added] = Index.try_emplace(key, 0);
			if (added) {
				if (Free.empty()) {
					found->second = uint32_t(Held.size());
					Held.emplace_back();
				} else {
					found->second = Free.back();
					Free.pop_back();
				}
				Held[found->second].Key = key;
			} else if (!whole && !Held[found->second].Loose) {
				return false;
			}
			Held[found->second].Loose = false;
			numbers[row] = found->second;
		}
		for (size_t row = head; row < before; ++row) {
			if (stays(row) || !Held[Numbers[row]].Loose) continue;
			Held[Numbers[row]].Loose = false;
			Index.erase(Held[Numbers[row]].Key);
			Lost.push_back(Numbers[row]);
		}
		Free.insert(Free.end(), Lost.begin(), Lost.end());
		Numbers = std::move(numbers);
		return true;
	}
}
