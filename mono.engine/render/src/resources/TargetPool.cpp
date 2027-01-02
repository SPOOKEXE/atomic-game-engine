#include "resources/TargetPool.hpp"

#include <algorithm>

namespace engine::render {
	TargetShape ShapeOf(const SDL_GPUTextureCreateInfo &info) {
		if (info.props != 0) return {};
		return {
			info.type,
			info.format,
			info.usage,
			info.width,
			info.height,
			info.layer_count_or_depth,
			info.num_levels,
			info.sample_count
		};
	}

	SDL_GPUTexture *TargetPool::Take(const TargetShape &shape) {
		if (!shape.IsValid()) return nullptr;
		// The newest, so that those nobody needs grow old.
		for (size_t index = Parked.size(); index-- > 0;) {
			const Entry &entry = Parked[index];
			if (entry.Frame == Frame || entry.Shape != shape) continue;
			SDL_GPUTexture *const texture = entry.Texture;
			Held -= entry.Bytes;
			Parked.erase(Parked.begin() + static_cast<ptrdiff_t>(index));
			return texture;
		}
		return nullptr;
	}

	void TargetPool::DropOldest(size_t count, std::vector<SDL_GPUTexture *> &drop) {
		for (size_t index = 0; index < count; ++index) {
			drop.push_back(Parked[index].Texture);
			Held -= Parked[index].Bytes;
		}
		Parked.erase(Parked.begin(), Parked.begin() + static_cast<ptrdiff_t>(count));
	}

	void TargetPool::Park(
		SDL_GPUTexture *texture, const TargetShape &shape, uint64_t bytes, std::vector<SDL_GPUTexture *> &drop
	) {
		if (texture == nullptr) return;
		if (!shape.IsValid() || bytes > MOST_BYTES) {
			drop.push_back(texture);
			return;
		}
		size_t over = 0;
		for (uint64_t left = Held; left + bytes > MOST_BYTES; ++over)
			left -= Parked[over].Bytes;
		DropOldest(over, drop);
		Parked.push_back({texture, shape, bytes, Frame});
		Held += bytes;
	}

	void TargetPool::NextFrame(std::vector<SDL_GPUTexture *> &drop) {
		++Frame;
		const auto young = std::ranges::find_if(Parked, [&](const Entry &entry) {
			return Frame - entry.Frame <= MOST_FRAMES;
		});
		DropOldest(static_cast<size_t>(young - Parked.begin()), drop);
	}

	void TargetPool::Clear(std::vector<SDL_GPUTexture *> &drop) {
		DropOldest(Parked.size(), drop);
	}
}
