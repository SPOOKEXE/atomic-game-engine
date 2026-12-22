#include "PairSort.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>

#include <algorithm>

namespace engine::physics {
	namespace {
		// Rows below which one thread's radix passes beat handing the list out.
		constexpr size_t PARALLEL_PAIRS = 16384;

		// Parts the pairs are split into by value, and the rows read to place the
		// cuts between them: eight a part keeps the fullest near twice the mean.
		constexpr size_t PARTS = 256;
		constexpr size_t SAMPLES = PARTS * 8;

		// Which part a pair belongs to: how many cuts are not above it.
		size_t PartOf(const std::array<CandidatePair, PARTS - 1> &cuts, const CandidatePair &pair) {
			size_t part = 0;
			for (size_t step = PARTS / 2; step != 0; step /= 2)
				part += cuts[part + step - 1] < pair || cuts[part + step - 1] == pair ? step : 0;
			return part;
		}

		void OrderSmall(
			std::vector<SourcedPair> &found,
			const std::vector<std::vector<SourcedPair>> &batches,
			std::vector<SourcedPair> &scratch,
			std::vector<CandidatePair> &pairs,
			std::vector<CandidateSource> &sources
		) {
			for (const std::vector<SourcedPair> &batch : batches)
				found.insert(found.end(), batch.begin(), batch.end());
			RadixSortPairMember(found, scratch, [](const SourcedPair &pair) { return pair.Pair.B.Id; });
			RadixSortPairMember(found, scratch, [](const SourcedPair &pair) { return pair.Pair.A.Id; });
			found.erase(std::unique(found.begin(), found.end()), found.end());
			pairs.resize(found.size());
			sources.resize(found.size());
			for (size_t at = 0; at < found.size(); at++) {
				pairs[at] = found[at].Pair;
				sources[at] = found[at].Source;
			}
		}
	}

	void OrderPairs(
		std::vector<SourcedPair> &found,
		const std::vector<std::vector<SourcedPair>> &batches,
		std::vector<SourcedPair> &scratch,
		std::vector<CandidatePair> &pairs,
		std::vector<CandidateSource> &sources
	) {
		// List 0 is `found` and the rest are the batches.
		const size_t lists = batches.size() + 1;
		const auto list = [&](size_t at) -> const std::vector<SourcedPair> & {
			return at == 0 ? found : batches[at - 1];
		};
		size_t total = 0;
		for (size_t at = 0; at < lists; at++)
			total += list(at).size();
		// By the count alone and never by the workers there are, so every machine
		// takes the same path.
		if (total < PARALLEL_PAIRS) {
			OrderSmall(found, batches, scratch, pairs, sources);
			return;
		}

		std::array<CandidatePair, PARTS - 1> cuts;
		{
			std::array<CandidatePair, SAMPLES> samples;
			size_t from = 0;
			size_t before = 0;
			for (size_t sample = 0; sample < SAMPLES; sample++) {
				const size_t row = sample * total / SAMPLES;
				while (row - before >= list(from).size())
					before += list(from++).size();
				samples[sample] = list(from)[row - before].Pair;
			}
			std::sort(samples.begin(), samples.end());
			for (size_t part = 1; part < PARTS; part++)
				cuts[part - 1] = samples[part * (SAMPLES / PARTS)];
		}

		// Where each list's rows of each part go. Parts come in order and, inside
		// one, the lists do, so equal rows keep the order they were found in.
		using Offsets = std::array<size_t, PARTS>;
		static thread_local std::vector<Offsets> ownerOffsets;
		std::vector<Offsets> &offsets = ownerOffsets;
		offsets.assign(lists, Offsets{});
		parallel::Jobs::For(
			lists,
			1,
			[&](size_t first, size_t last) {
				for (size_t at = first; at < last; at++)
					for (const SourcedPair &row : list(at))
						offsets[at][PartOf(cuts, row.Pair)]++;
			},
			2
		);
		std::array<size_t, PARTS + 1> starts{};
		size_t next = 0;
		for (size_t part = 0; part < PARTS; part++) {
			starts[part] = next;
			for (Offsets &offset : offsets) {
				const size_t count = offset[part];
				offset[part] = next;
				next += count;
			}
		}
		starts[PARTS] = next;

		if (scratch.size() < total) scratch.resize(total);
		parallel::Jobs::For(
			lists,
			1,
			[&](size_t first, size_t last) {
				for (size_t at = first; at < last; at++)
					for (const SourcedPair &row : list(at))
						scratch[offsets[at][PartOf(cuts, row.Pair)]++] = row;
			},
			2
		);

		std::array<size_t, PARTS + 1> kept{};
		parallel::Jobs::For(
			PARTS,
			1,
			[&](size_t first, size_t last) {
				for (size_t part = first; part < last; part++) {
					const auto begin = scratch.begin() + static_cast<std::ptrdiff_t>(starts[part]);
					const auto end = scratch.begin() + static_cast<std::ptrdiff_t>(starts[part + 1]);
					// The source settles equal pairs, so the one kept does not hang
					// on how this library's sort treats them.
					std::sort(begin, end, [](const SourcedPair &left, const SourcedPair &right) {
						if (!(left.Pair == right.Pair)) return left.Pair < right.Pair;
						if (left.Source.First != right.Source.First)
							return left.Source.First < right.Source.First;
						return left.Source.Second < right.Source.Second;
					});
					kept[part + 1] = static_cast<size_t>(std::unique(begin, end) - begin);
				}
			},
			2
		);
		for (size_t part = 0; part < PARTS; part++)
			kept[part + 1] += kept[part];

		pairs.resize(kept[PARTS]);
		sources.resize(kept[PARTS]);
		parallel::Jobs::For(
			PARTS,
			1,
			[&](size_t first, size_t last) {
				for (size_t part = first; part < last; part++)
					for (size_t to = kept[part], from = starts[part]; to < kept[part + 1]; to++, from++) {
						pairs[to] = scratch[from].Pair;
						sources[to] = scratch[from].Source;
					}
			},
			2
		);
	}
}
