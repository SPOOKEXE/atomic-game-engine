#include "TerrainBlocks.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace engine::render {
	bool TerrainBlocks::TakeRun(Runs &runs, uint32_t count, uint32_t &first) {
		if (count == 0) {
			first = 0;
			return true;
		}
		const auto run = std::ranges::find_if(runs, [&](const auto &row) { return row.second >= count; });
		if (run == runs.end()) return false;
		first = run->first;
		const uint32_t left = run->second - count;
		const auto next = runs.erase(run);
		if (left != 0) runs.emplace_hint(next, first + count, left);
		return true;
	}

	void TerrainBlocks::GiveRun(Runs &runs, uint32_t first, uint32_t count) {
		if (count == 0) return;
		const auto at = runs.emplace(first, count).first;
		if (const auto next = std::next(at); next != runs.end() && first + count == next->first) {
			at->second += next->second;
			runs.erase(next);
		}
		if (at == runs.begin()) return;
		if (const auto before = std::prev(at); before->first + before->second == first) {
			before->second += at->second;
			runs.erase(at);
		}
	}

	bool TerrainBlocks::TakeIn(Block &block, const Room &chunk, Place &place) {
		if (!TakeRun(block.Vertices, chunk.Vertices, place.FirstVertex)) return false;
		if (!TakeRun(block.Indices, chunk.Indices, place.FirstIndex)) {
			GiveRun(block.Vertices, place.FirstVertex, chunk.Vertices);
			return false;
		}
		++block.Chunks;
		return true;
	}

	std::optional<TerrainBlocks::Place> TerrainBlocks::Take(const Room &chunk) {
		Place place;
		for (size_t index = 0; index < Blocks.size(); ++index) {
			place.Block = uint32_t(index);
			if (Blocks[index].Size != Room{} && TakeIn(Blocks[index], chunk, place)) return place;
		}
		const auto size = [](uint32_t open, uint32_t least, uint32_t most, uint32_t all, uint32_t chunk) {
			return std::min(std::max(std::clamp(open, least, most), chunk), all - open);
		};
		const Room fresh{
			size(
				Open.Vertices,
				Bounds.Smallest.Vertices,
				Bounds.Largest.Vertices,
				Bounds.All.Vertices,
				chunk.Vertices
			),
			size(
				Open.Indices,
				Bounds.Smallest.Indices,
				Bounds.Largest.Indices,
				Bounds.All.Indices,
				chunk.Indices
			)
		};
		if (fresh.Vertices < chunk.Vertices || fresh.Indices < chunk.Indices || fresh.Vertices == 0 ||
			fresh.Indices == 0)
			return std::nullopt;
		const auto closed = std::ranges::find(Blocks, Room{}, &Block::Size);
		place.Block = uint32_t(closed - Blocks.begin());
		if (closed == Blocks.end()) Blocks.emplace_back();
		Block &block = Blocks[place.Block];
		block.Size = fresh;
		block.Vertices = {{0u, fresh.Vertices}};
		block.Indices = {{0u, fresh.Indices}};
		Open.Vertices += fresh.Vertices;
		Open.Indices += fresh.Indices;
		(void)TakeIn(block, chunk, place);
		return place;
	}

	void TerrainBlocks::Give(const Place &place, const Room &chunk) {
		Block &block = Blocks[place.Block];
		GiveRun(block.Vertices, place.FirstVertex, chunk.Vertices);
		GiveRun(block.Indices, place.FirstIndex, chunk.Indices);
		--block.Chunks;
	}

	std::vector<uint32_t> TerrainBlocks::CloseEmpty(bool all) {
		std::vector<uint32_t> closed;
		for (size_t index = 0; index < Blocks.size(); ++index) {
			Block &block = Blocks[index];
			if (block.Size == Room{} || block.Chunks != 0) continue;
			if (!std::exchange(all, true)) continue;
			Open.Vertices -= block.Size.Vertices;
			Open.Indices -= block.Size.Indices;
			block = {};
			closed.push_back(uint32_t(index));
		}
		return closed;
	}
}
