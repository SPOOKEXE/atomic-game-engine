// See `GroundPieces.hpp`.

#include "GroundPieces.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/terrain/TerrainSurface.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace engine::scene::detail {
	namespace {
		// Heights of the squares last made, kept because an edit does not change them and they
		// are most of what making one again costs. Under 2 MiB.
		class KeptColumns {
		  public:
			std::shared_ptr<const TerrainColumn>
			Get(const TerrainField &field, uint64_t ground, const GroundSquare &square) {
				const auto same = [&](const Row &row) {
					return row.Ground == ground && row.Column->X == square.X && row.Column->Z == square.Z;
				};
				{
					const std::lock_guard guard(Lock);
					if (const auto at = std::ranges::find_if(Rows, same); at != Rows.end()) {
						// The last used is last.
						std::rotate(at, at + 1, Rows.end());
						return Rows.back().Column;
					}
				}
				Row made{
					ground,
					std::make_shared<const TerrainColumn>(SampleTerrainColumn(field, square.X, square.Z, 0))
				};
				const std::lock_guard guard(Lock);
				if (Rows.size() >= MOST) Rows.erase(Rows.begin());
				Rows.push_back(made);
				return made.Column;
			}

		  private:
			static constexpr size_t MOST = 256;
			struct Row {
				uint64_t Ground = 0;
				std::shared_ptr<const TerrainColumn> Column;
			};
			std::mutex Lock;
			std::vector<Row> Rows;
		};

		// The chunks above each other that a square is made of, lowest first.
		std::vector<int32_t> ChunksOf(
			const TerrainSnapshot &ground, const TerrainColumn &column, const TerrainEditedColumn *edited
		) {
			std::vector<int32_t> chunks;
			const double side = double(ground.VoxelSize) * TERRAIN_CHUNK_CELLS;
			if (ground.Height != nullptr) {
				// A surface vertex can sit a cell away from the height it stands for.
				const auto low = int32_t(std::floor((double(column.Lowest) - ground.VoxelSize) / side));
				const auto high = int32_t(std::floor((double(column.Highest) + ground.VoxelSize) / side));
				for (int32_t y = low; y <= high; ++y)
					chunks.push_back(y);
			}
			if (edited != nullptr) {
				const std::span<const int32_t> heights = edited->Heights();
				chunks.insert(chunks.end(), heights.begin(), heights.end());
			}
			std::ranges::sort(chunks);
			const auto spare = std::ranges::unique(chunks);
			chunks.erase(spare.begin(), spare.end());
			return chunks;
		}

		// Meshes a square. Starts no job and waits for none, see `GroundPiece`.
		GroundMesh MakeGround(
			const TerrainSnapshot &ground, const GroundPiece::Key &key, const TerrainEditedColumn *edited
		) {
			ENGINE_PROFILE_CAT("mesh ground square", core::ProfileCategory::Terrain);
			ENGINE_DELTA("scene.terrain.squares.mesh");
			static KeptColumns kept;
			const GroundSquare &square = key.Square;
			const TerrainField field = ground.Field();
			const bool round = ground.Round != nullptr;
			const std::shared_ptr<const TerrainColumn> column =
				round ? nullptr : kept.Get(field, key.Ground, square);
			const std::vector<int32_t> chunks =
				round ? std::vector<int32_t>{square.Y} : ChunksOf(ground, *column, edited);
			const TerrainSurroundings around = TerrainSurroundings::Uniform(0);
			const double side = double(ground.VoxelSize) * TERRAIN_CHUNK_CELLS;
			// What the mesh's own zero is above the world's.
			const double base = chunks.empty() ? 0.0 : double(chunks.front()) * side;
			const float step = ground.VoxelSize / TERRAIN_VERTEX_STEPS;
			EditableMeshGeometry mesh;
			for (const int32_t chunk : chunks) {
				const TerrainChunkKey place{square.X, chunk, square.Z, 0};
				const TerrainChunkSurface surface = round ? MeshTerrainChunk(field, place, around, true)
														  : MeshTerrainChunk(field, *column, place, around);
				const auto first = uint32_t(mesh.Positions.size());
				const float up = float(double(chunk) * side - base);
				for (const TerrainVertex &vertex : surface.Vertices) {
					mesh.Positions.push_back(
						{float(vertex.Position[0]) * step,
						 float(vertex.Position[1]) * step + up,
						 float(vertex.Position[2]) * step}
					);
					mesh.Normals.push_back(UnpackTerrainNormal(vertex.Normal));
				}
				for (const uint16_t part : surface.Indices)
					mesh.Indices.push_back(first + part);
			}
			core::Vector3 least{}, most{};
			if (!mesh.Positions.empty()) least = most = mesh.Positions.front();
			for (const core::Vector3 &position : mesh.Positions) {
				least = {
					std::min(least.X, position.X),
					std::min(least.Y, position.Y),
					std::min(least.Z, position.Z)
				};
				most = {
					std::max(most.X, position.X), std::max(most.Y, position.Y), std::max(most.Z, position.Z)
				};
			}
			const core::Vector3 middle = (least + most) * 0.5f;
			for (core::Vector3 &position : mesh.Positions)
				position = position - middle;
			mesh.UVs.resize(mesh.Positions.size());
			mesh.Colours.resize(mesh.Positions.size(), {1.0f, 1.0f, 1.0f});
			mesh.Alphas.resize(mesh.Positions.size(), 0.0f);
			GroundMesh out;
			out.Centre = {square.X * side + middle.X, base + middle.Y, square.Z * side + middle.Z};
			out.HalfExtent = (most - least) * 0.5f;
			out.Mesh = PrepareEditableMesh(std::move(mesh));
			return out;
		}

		std::tuple<int32_t, int32_t, int32_t> PlaceOf(const GroundSquare &square) {
			return {square.X, square.Z, square.Y};
		}
	}

	uint64_t RecipeOverSquare(const TerrainSnapshot &ground, const GroundSquare &square) {
		// The meshes read two samples past their square.
		const double voxel = ground.VoxelSize, side = double(TERRAIN_CHUNK_CELLS) * voxel, more = 3.0 * voxel;
		const std::array<double, 2> low{square.X * side - more, square.Z * side - more};
		return ground.RecipeOver(low, {low[0] + side + 2.0 * more, low[1] + side + 2.0 * more});
	}

	GroundPiece::Key
	GroundPiece::KeyOf(const TerrainSnapshot &ground, const GroundSquare &square, uint64_t signature) {
		return {
			TerrainMix(RecipeOverSquare(ground, square), std::bit_cast<uintptr_t>(ground.Height)),
			signature,
			square
		};
	}

	std::shared_ptr<GroundPiece> GroundPiece::Of(const Key &key) {
		struct KeyHash {
			size_t operator()(const Key &of) const {
				const uint64_t square = uint64_t(uint32_t(of.Square.X)) << 32 | uint32_t(of.Square.Z);
				return size_t(
					TerrainMix(TerrainMix(of.Ground, of.Signature), square) + uint32_t(of.Square.Y)
				);
			}
		};
		struct Table {
			std::mutex Lock;
			std::unordered_map<Key, std::weak_ptr<GroundPiece>, KeyHash> Pieces;
			size_t Sweep = 1024;
		};
		static Table table;
		const std::lock_guard guard(table.Lock);
		std::weak_ptr<GroundPiece> &row = table.Pieces[key];
		if (auto held = row.lock()) return held;
		auto made = std::make_shared<GroundPiece>(key);
		row = made;
		if (table.Pieces.size() >= table.Sweep) {
			std::erase_if(table.Pieces, [](const auto &entry) { return entry.second.expired(); });
			table.Sweep = std::max<size_t>(1024, table.Pieces.size() * 2);
		}
		return made;
	}

	const GroundMesh &GroundPiece::Get(const TerrainSnapshot &ground, const TerrainEditedColumn *edited) {
		std::call_once(Once, [&] {
			Mesh = MakeGround(ground, Made, edited);
			Done.store(true, std::memory_order_release);
		});
		return Mesh;
	}

	const std::shared_ptr<GroundPiece> &
	GroundPiecesHeld::Hold(const TerrainSnapshot &ground, const GroundSquare &square, uint64_t signature) {
		const GroundPiece::Key key = GroundPiece::KeyOf(ground, square, signature);
		const auto at = std::ranges::lower_bound(Pieces, PlaceOf(square), {}, [](const auto &piece) {
			return PlaceOf(piece->Of().Square);
		});
		if (at == Pieces.end() || (*at)->Of().Square != square)
			return *Pieces.insert(at, GroundPiece::Of(key));
		if ((*at)->Of() != key) *at = GroundPiece::Of(key);
		return *at;
	}

	void GroundPiecesHeld::MakeAhead(
		const TerrainSnapshot &ground,
		const std::shared_ptr<const std::vector<TerrainEditedColumn>> &columns,
		std::span<const GroundSquare> squares,
		std::span<const uint64_t> signatures,
		bool alone
	) {
		ENGINE_PROFILE_CAT("begin ground ahead", core::ProfileCategory::Terrain);
		// Without workers the tick itself would do it.
		if (squares.empty() || (!alone && parallel::Jobs::WorkerCount() == 0)) return;
		std::shared_ptr<const TerrainSnapshot> shared;
		for (size_t index = 0; index < squares.size(); ++index) {
			const GroundPiece *const before = [&]() -> const GroundPiece * {
				const auto at =
					std::ranges::lower_bound(Pieces, PlaceOf(squares[index]), {}, [](const auto &piece) {
						return PlaceOf(piece->Of().Square);
					});
				return at != Pieces.end() && (*at)->Of().Square == squares[index] ? at->get() : nullptr;
			}();
			const std::shared_ptr<GroundPiece> piece = Hold(ground, squares[index], signatures[index]);
			// Begun in an earlier tick.
			if (piece.get() == before) continue;
			if (shared == nullptr) shared = std::make_shared<const TerrainSnapshot>(ground);
			(void)Ahead.Start("ground.ahead", [piece, shared, columns] {
				// Nobody wants it any more.
				if (piece.use_count() == 1) return;
				(void)piece->Get(*shared, EditedColumnAt(*columns, piece->Of().Square));
			});
		}
	}

	void GroundPiecesHeld::KeepOnly(std::span<const GroundSquare> squares) {
		ENGINE_PROFILE_CAT("let ground ahead go", core::ProfileCategory::Terrain);
		std::vector<std::shared_ptr<GroundPiece>> gone;
		std::erase_if(Pieces, [&](std::shared_ptr<GroundPiece> &piece) {
			if (std::ranges::binary_search(squares, piece->Of().Square)) return false;
			// One that is still to be made is its task's alone, which then leaves it.
			if (piece->Ready()) gone.push_back(std::move(piece));
			return true;
		});
		// To give meshes back can wait for every other thread that asks for memory.
		if (!gone.empty() && parallel::Jobs::WorkerCount() != 0)
			(void)Ahead.Start("ground.let-go", [gone = std::move(gone)]() mutable { gone.clear(); });
	}

	void GroundPiecesHeld::Follow(const TerrainSnapshot &ground) {
		// Cubes of places left long ago are worked out again if somebody comes back.
		constexpr size_t MOST_KNOWN = 1u << 18;
		if (Recipe != ground.Recipe) {
			Recipe = ground.Recipe;
			Grown.clear();
			Empties.clear();
		}
		if (Grown.size() > MOST_KNOWN || Empties.size() > MOST_KNOWN) {
			decltype(Grown) near;
			for (const std::shared_ptr<GroundPiece> &piece : Pieces)
				if (const auto at = Grown.find(piece->Of().Square); at != Grown.end()) near.insert(*at);
			Grown = std::move(near);
			Empties.clear();
		}
		if (Volume == ground.Volume) return;
		const auto add = [&](const TerrainPlacedBrick &brick, bool in) {
			uint64_t part = TerrainMix(uint32_t(brick.Key.X), uint32_t(brick.Key.Y));
			part = TerrainMix(TerrainMix(part, uint32_t(brick.Key.Z)), brick.Signature);
			// A chunk reads two corners past its own.
			const auto range = [](int32_t key) {
				const int64_t low = int64_t(key) * TERRAIN_BRICK;
				return std::pair{int32_t((low - 3) >> 5), int32_t((low + TERRAIN_BRICK + 1) >> 5)};
			};
			static_assert(TERRAIN_CHUNK_CELLS == 1 << 5);
			const auto [x0, x1] = range(brick.Key.X);
			const auto [y0, y1] = range(brick.Key.Y);
			const auto [z0, z1] = range(brick.Key.Z);
			for (int32_t x = x0; x <= x1; ++x)
				for (int32_t y = y0; y <= y1; ++y)
					for (int32_t z = z0; z <= z1; ++z) {
						CubeEdits &edits = Edited[{x, z, y}];
						edits.Sum += in ? part : uint64_t(0) - part;
						edits.Bricks += in ? 1u : ~0u;
						if (edits.Bricks == 0) Edited.erase({x, z, y});
					}
		};
		static const TerrainVolume NONE;
		EachTerrainDifference(
			Volume != nullptr ? *Volume : NONE,
			ground.Volume != nullptr ? *ground.Volume : NONE,
			[&](const TerrainPlacedBrick *before, const TerrainPlacedBrick *after) {
				if (before != nullptr) add(*before, false);
				if (after != nullptr) add(*after, true);
			}
		);
		Volume = ground.Volume;
	}

	void GroundPiecesHeld::Passes(
		const TerrainSnapshot &ground, std::span<const GroundSquare> cubes, std::span<uint8_t> out
	) {
		ENGINE_PROFILE_CAT("look for round ground", core::ProfileCategory::Terrain);
		std::vector<GroundSquare> asked;
		for (const GroundSquare &cube : cubes)
			if (Grown.try_emplace(cube, false).second) asked.push_back(cube);
		std::vector<uint8_t> answers(asked.size());
		const TerrainField field = ground.Field();
		parallel::Jobs::For(
			asked.size(),
			64,
			[&](size_t from, size_t to) {
				for (size_t index = from; index < to; ++index)
					answers[index] =
						RoundGroundIn(field, {asked[index].X, asked[index].Y, asked[index].Z, 0});
			},
			64
		);
		for (size_t index = 0; index < asked.size(); ++index)
			Grown[asked[index]] = answers[index] != 0;
		for (size_t index = 0; index < cubes.size(); ++index)
			out[index] = SignatureOf(ground, cubes[index]) != 0;
	}

	uint64_t GroundPiecesHeld::SignatureOf(const TerrainSnapshot &ground, const GroundSquare &cube) const {
		const auto edited = Edited.find(cube);
		const auto grown = Grown.find(cube);
		uint64_t key = 0;
		if (edited != Edited.end())
			key = TerrainMix(ground.Recipe, edited->second.Sum);
		else if (grown == Grown.end() ? RoundGroundIn(ground.Field(), {cube.X, cube.Y, cube.Z, 0})
									  : grown->second)
			key = ground.Recipe;
		else
			return 0;
		if (key == 0) key = 1;
		const auto empty = Empties.find(cube);
		return empty != Empties.end() && empty->second == key ? 0 : key;
	}

	void GroundPiecesHeld::Tend() {
		if (Ahead.Outstanding() != 0) Ahead.Poll();
	}

	bool GroundPiecesHeld::PutOff(const GroundSquare &cube) const {
		return std::ranges::find(Late, cube) == Late.end();
	}

	void GroundPiecesHeld::EndCall(std::span<const GroundSquare> later) {
		Late.assign(later.begin(), later.end());
	}

	bool GroundPiecesHeld::Made(const GroundSquare &square, uint64_t signature) const {
		const auto at = std::ranges::lower_bound(Pieces, PlaceOf(square), {}, [](const auto &piece) {
			return PlaceOf(piece->Of().Square);
		});
		return at != Pieces.end() && (*at)->Of().Square == square && (*at)->Of().Signature == signature &&
			   (*at)->Ready();
	}

	void GroundPiecesHeld::Look(Flight &flight, double extent, double reach, size_t most) {
		ENGINE_PROFILE_CAT("look round a flight", core::ProfileCategory::Terrain);
		ENGINE_DELTA("scene.terrain.flight.look");
		// Cubes of places flown over are forgotten at so many.
		constexpr size_t MOST_KNOWN = 1u << 17;
		if (flight.Forget || flight.Known.size() > MOST_KNOWN) flight.Known.clear();
		const TerrainSnapshot &ground = *flight.Ground;
		const TerrainField field = ground.Field();
		auto wanted = std::make_shared<GroundWanted>();
		const bool built = ground.Volume != nullptr && !ground.Volume->Bricks().empty();
		// Ground as steep as a mesh shows it comes no nearer than this, wherever it is.
		constexpr double STEEP = 2.5;
		if (built || std::abs(ground.Round->RoughAt(flight.Eye, reach * STEEP)) <= reach * STEEP) {
			const auto radius = int64_t(std::ceil(reach / extent));
			std::array<int64_t, 3> middle{};
			for (size_t axis = 0; axis < 3; ++axis)
				middle[axis] = int64_t(std::floor(flight.Eye[axis] / extent));
			for (int64_t z = -radius; z <= radius; ++z)
				for (int64_t y = -radius; y <= radius; ++y) {
					if (flight.Stop.load(std::memory_order_relaxed)) return;
					for (int64_t x = -radius; x <= radius; ++x) {
						const std::array<int64_t, 3> key{middle[0] + x, middle[1] + y, middle[2] + z};
						double away = 0.0;
						bool fits = true;
						for (size_t axis = 0; axis < 3; ++axis) {
							const double low = double(key[axis]) * extent;
							const double part =
								std::max({low - flight.Eye[axis], 0.0, flight.Eye[axis] - low - extent});
							away += part * part;
							fits = fits && key[axis] > INT32_MIN / 64 && key[axis] < INT32_MAX / 64;
						}
						if (!fits || away > reach * reach) continue;
						const TerrainChunkKey chunk{int32_t(key[0]), int32_t(key[1]), int32_t(key[2]), 0};
						const GroundSquare cube{chunk.X, chunk.Z, chunk.Y};
						const auto [known, fresh] = flight.Known.try_emplace(cube, false);
						if (fresh) known->second = RoundGroundIn(field, chunk);
						// A chunk reads two corners past its own.
						const auto touched = [&] {
							constexpr int32_t SIDE = TERRAIN_CHUNK_CELLS;
							return ground.Volume->Touches(
								{chunk.X * SIDE - 3, chunk.Y * SIDE - 3, chunk.Z * SIDE - 3},
								{(chunk.X + 1) * SIDE + 3, (chunk.Y + 1) * SIDE + 3, (chunk.Z + 1) * SIDE + 3}
							);
						};
						if (known->second || (built && touched())) wanted->Squares.push_back({cube, away});
					}
				}
			const auto order = [](const GroundWanted::Square &of) {
				return std::tuple(of.DistanceSquared, of.Key);
			};
			std::ranges::sort(wanted->Squares, {}, order);
			if (wanted->Squares.size() > most) wanted->Squares.resize(most);
		}
		flight.Wanted = std::move(wanted);
		flight.Found.store(true, std::memory_order_release);
	}

	std::shared_ptr<const GroundWanted> GroundPiecesHeld::Flown(
		const TerrainSnapshot &ground,
		const std::array<double, 3> &eye,
		double extent,
		double reach,
		size_t most,
		bool &wait
	) {
		ENGINE_PROFILE_CAT("follow a flight", core::ProfileCategory::Terrain);
		const auto apart = [&](const std::array<double, 3> &from) {
			return std::hypot(eye[0] - from[0], eye[1] - from[1], eye[2] - from[2]);
		};
		wait = true;
		if (!std::isfinite(eye[0] + eye[1] + eye[2])) return nullptr;
		const double step = apart(std::exchange(LastEye, eye));
		if (Looking != nullptr && Looking->Found.load(std::memory_order_acquire)) {
			Seen = std::exchange(Looking, nullptr);
			for (const GroundWanted::Square &want : Seen->Wanted->Squares)
				Grown.try_emplace(want.Key, Seen->Known.at(want.Key));
		}
		if (Looking != nullptr && (apart(Looking->Eye) > reach || Looking->Ground->Recipe != ground.Recipe)) {
			Looking->Stop.store(true, std::memory_order_relaxed);
			Looking = nullptr;
		}
		// Kept even so, for what it knows: to let go of that takes the tick too long.
		const bool here =
			Seen != nullptr && apart(Seen->Eye) <= reach && Seen->Ground->Recipe == ground.Recipe;
		const bool current =
			here && Seen->Ground->Volume == ground.Volume && apart(Seen->Eye) <= extent * 0.25;
		wait = !current;
		// It would be through all of it before the first cube is solid.
		if (step > reach / 8.0) return nullptr;
		if (!current && Looking == nullptr) {
			Looking = std::make_shared<Flight>();
			Looking->Ground = std::make_shared<const TerrainSnapshot>(ground);
			Looking->Eye = eye;
			if (Seen != nullptr) {
				Looking->Known = std::move(Seen->Known);
				Looking->Forget = Seen->Ground->Recipe != ground.Recipe;
			}
			(void)Ahead.Start("ground.look", [flight = Looking, extent, reach, most]() mutable {
				Look(*flight, extent, reach, most);
				// What nobody waits for any more goes here, and not at the end of a tick.
				flight.reset();
			});
		}
		return here ? Seen->Wanted : nullptr;
	}

	const TerrainEditedColumn *
	EditedColumnAt(std::span<const TerrainEditedColumn> columns, const GroundSquare &square) {
		const auto at = std::ranges::lower_bound(columns, square, {}, [](const TerrainEditedColumn &column) {
			return GroundSquare{column.X, column.Z};
		});
		return at != columns.end() && at->X == square.X && at->Z == square.Z ? &*at : nullptr;
	}
}
