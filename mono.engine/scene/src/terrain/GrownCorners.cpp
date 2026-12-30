// See `GrownCorners.hpp`.

#include "GrownCorners.hpp"

#include <algorithm>
#include <bit>
#include <limits>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::scene::detail {
	namespace {
		struct GrownKey {
			uint64_t Ground = 0;
			std::array<int32_t, 3> Place{};
			uint32_t Voxel = 0;
			bool operator==(const GrownKey &) const = default;
		};
		struct GrownKeyHash {
			size_t operator()(const GrownKey &key) const {
				const uint64_t across = uint64_t(uint32_t(key.Place[0])) << 32 | uint32_t(key.Place[1]);
				const uint64_t rest = uint64_t(uint32_t(key.Place[2])) << 32 | key.Voxel;
				return size_t(TerrainMix(TerrainMix(key.Ground, across), rest));
			}
		};

		// The last used of something, by where it is.
		template <class Kept> class GrownTable {
		  public:
			explicit GrownTable(size_t most) : Most(most) {}

			std::shared_ptr<Kept> Get(const GrownKey &key) {
				const std::lock_guard guard(Lock);
				const auto at = Rows.find(key);
				if (at == Rows.end()) return nullptr;
				at->second.Used = ++Clock;
				return at->second.What;
			}
			// Gives what is there, for somebody may have been faster.
			std::shared_ptr<Kept> Put(const GrownKey &key, std::shared_ptr<Kept> what) {
				// Given back after the lock.
				std::vector<std::shared_ptr<Kept>> gone;
				const std::lock_guard guard(Lock);
				if (Rows.size() >= Most) MakeRoom(gone);
				Row &row = Rows.try_emplace(key, Row{std::move(what), 0}).first->second;
				row.Used = ++Clock;
				return row.What;
			}

		  private:
			struct Row {
				std::shared_ptr<Kept> What;
				uint64_t Used = 0;
			};
			// A quarter of them goes at once, or each new one would go over all.
			void MakeRoom(std::vector<std::shared_ptr<Kept>> &gone) {
				std::vector<uint64_t> used;
				used.reserve(Rows.size());
				for (const auto &[key, row] : Rows)
					used.push_back(row.Used);
				const auto last = used.begin() + std::ptrdiff_t(used.size() / 4);
				std::ranges::nth_element(used, last);
				std::erase_if(Rows, [&, until = *last](auto &entry) {
					if (entry.second.Used > until) return false;
					gone.push_back(std::move(entry.second.What));
					return true;
				});
			}

			std::mutex Lock;
			std::unordered_map<GrownKey, Row, GrownKeyHash> Rows;
			uint64_t Clock = 0;
			size_t Most;
		};

		// 32 MiB of bricks at the most, which is the ground round some dozen people who dig.
		GrownTable<GrownBrick> &Bricks() {
			static GrownTable<GrownBrick> table(2048);
			return table;
		}
		// 5 MiB.
		GrownTable<const GrownSides> &Sides() {
			static GrownTable<const GrownSides> table(1024);
			return table;
		}
	}

	GrownBrick::GrownBrick() {
		for (std::atomic<float> &corner : Held)
			corner.store(std::numeric_limits<float>::quiet_NaN(), std::memory_order_relaxed);
	}

	std::shared_ptr<GrownBrick>
	GrownBrickOf(uint64_t ground, float voxelSize, const TerrainBrickKey &key, bool make) {
		const GrownKey place{ground, {key.X, key.Y, key.Z}, std::bit_cast<uint32_t>(voxelSize)};
		auto held = Bricks().Get(place);
		if (held != nullptr || !make) return held;
		return Bricks().Put(place, std::make_shared<GrownBrick>());
	}

	std::shared_ptr<const GrownSides>
	GrownSidesOf(uint64_t ground, float voxelSize, const std::array<int32_t, 3> &chunk) {
		return Sides().Get({ground, chunk, std::bit_cast<uint32_t>(voxelSize)});
	}

	void KeepGrownSides(
		uint64_t ground,
		float voxelSize,
		const std::array<int32_t, 3> &chunk,
		std::shared_ptr<const GrownSides> sides
	) {
		(void)Sides().Put({ground, chunk, std::bit_cast<uint32_t>(voxelSize)}, std::move(sides));
	}
}
