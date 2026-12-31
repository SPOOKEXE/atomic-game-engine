// See `GrownCorners.hpp`.

#include "GrownCorners.hpp"

#include <algorithm>
#include <bit>
#include <limits>
#include <memory>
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

		// One table in parts, or every thread of a large edit would wait at one lock.
		template <class Kept> class GrownTables {
		  public:
			explicit GrownTables(size_t most) {
				for (std::unique_ptr<GrownTable<Kept>> &part : Parts)
					part = std::make_unique<GrownTable<Kept>>(most / PARTS);
			}
			std::shared_ptr<Kept> Get(const GrownKey &key) {
				return PartOf(key).Get(key);
			}
			std::shared_ptr<Kept> Put(const GrownKey &key, std::shared_ptr<Kept> what) {
				return PartOf(key).Put(key, std::move(what));
			}

		  private:
			static constexpr size_t PARTS = 32;
			GrownTable<Kept> &PartOf(const GrownKey &key) {
				// Not the bits the table itself sorts by.
				return *Parts[(GrownKeyHash{}(key) >> 48) % PARTS];
			}
			std::array<std::unique_ptr<GrownTable<Kept>>, PARTS> Parts;
		};

		// 32 MiB of bricks at the most, which is the ground round some dozen people who dig.
		GrownTables<GrownBrick> &Bricks() {
			static GrownTables<GrownBrick> table(2048);
			return table;
		}
		// 10 MiB: a square kilometre of a voxel to the metre.
		GrownTables<GrownHeights> &Lattices() {
			static GrownTables<GrownHeights> table(16'384);
			return table;
		}
		// 5 MiB.
		GrownTables<const GrownSides> &Sides() {
			static GrownTables<const GrownSides> table(1024);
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

	const std::array<double, size_t(GrownHeights::SIDE) * GrownHeights::SIDE> &GrownHeights::All() {
		std::call_once(Once, [this] {
			const size_t across = (Of.Axis + 1) % 3, along = (Of.Axis + 2) % 3;
			std::array<PlanetPlace, size_t(SIDE) * SIDE> ways;
			for (int32_t row = 0; row < SIDE; ++row)
				for (int32_t column = 0; column < SIDE; ++column) {
					PlanetPlace way{};
					way[Of.Axis] = Of.Sign;
					way[across] = (double(Of.At[0]) * SIDE + column) / Of.Steps;
					way[along] = (double(Of.At[1]) * SIDE + row) / Of.Steps;
					const double length = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
					ways[size_t(row) * SIDE + size_t(column)] = {
						way[0] / length, way[1] / length, way[2] / length
					};
				}
			Of.Land->HeightsAt(ways, 0.0, Heights);
			Filled.store(true, std::memory_order_release);
		});
		return Heights;
	}

	std::shared_ptr<GrownHeights>
	GrownHeightsOf(uint64_t ground, float voxelSize, const GrownHeights::Place &place, size_t body) {
		const GrownKey key{
			ground,
			{place.At[0], place.At[1], int32_t(body * 6 + place.Axis * 2 + (place.Sign < 0.0 ? 1 : 0))},
			std::bit_cast<uint32_t>(voxelSize)
		};
		auto held = Lattices().Get(key);
		return held != nullptr ? held : Lattices().Put(key, std::make_shared<GrownHeights>(place));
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
