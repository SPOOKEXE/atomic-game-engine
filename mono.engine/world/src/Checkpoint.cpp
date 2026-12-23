#include <engine/world/Checkpoint.hpp>

#include <algorithm>
#include <utility>

namespace engine::world {

	CheckpointPiece CutCheckpoint(const Checkpoint &checkpoint, uint64_t offset) {
		CheckpointPiece piece;
		piece.World = checkpoint.World;
		piece.Tick = checkpoint.Tick;
		piece.Applied = checkpoint.Applied;
		piece.Total = checkpoint.State.size();
		piece.Offset = std::min<uint64_t>(offset, piece.Total);

		const size_t size = std::min<size_t>(CHECKPOINT_PIECE_BYTES, piece.Total - piece.Offset);
		const auto first = checkpoint.State.begin() + static_cast<ptrdiff_t>(piece.Offset);
		piece.Bytes.assign(first, first + static_cast<ptrdiff_t>(size));
		return piece;
	}

	bool CheckpointAssembly::Add(CheckpointPiece piece) {
		if (piece.Offset == 0) {
			Gathered = {piece.World, piece.Tick, {}, piece.Applied};
			Total = piece.Total;
		}

		const bool follows = piece.World.IsValid() && piece.World == Gathered.World &&
							 piece.Tick == Gathered.Tick && piece.Applied == Gathered.Applied &&
							 piece.Total == Total &&
							 piece.Offset == Gathered.State.size();
		if (!follows || Total == 0 || Total > MAXIMUM_CHECKPOINT_BYTES || piece.Bytes.empty() ||
			piece.Bytes.size() > Total - piece.Offset) {
			Gathered = {};
			Total = 0;
			return false;
		}

		Gathered.State.insert(Gathered.State.end(), piece.Bytes.begin(), piece.Bytes.end());
		return Gathered.State.size() == Total;
	}

	Checkpoint CheckpointAssembly::Take() {
		if (Total == 0 || Gathered.State.size() != Total) {
			return {};
		}
		Total = 0;
		return std::exchange(Gathered, {});
	}
}
