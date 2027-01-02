// The streaming half of `TextureTable`: requests in, device copies out.

#include "diagnostics/GpuTransfers.hpp"
#include "diagnostics/SubmissionTimings.hpp"
#include "resources/GpuHeap.hpp"
#include "resources/TextureFormatSupport.hpp"
#include "resources/TextureResidencyPlan.hpp"

#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/render/resources/TextureTable.hpp>

#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <atomic>
#include <cmath>

namespace engine::render {
	namespace {
		// A request holds for a second; past that the texture falls back.
		constexpr uint64_t HOLD_FRAMES = 60;
		// Frames a level takes to blend in or out.
		constexpr float FADE_FRAMES = 12;
		// Frames after which nothing in flight samples a replaced texture.
		constexpr uint64_t RETIRE_FRAMES = 3;
		// What a texture used by a pass that cannot say how large it draws is worth.
		constexpr float WHOLE_PRIORITY = 1e5f, WARM_PRIORITY = 1e6f;
	}

	void TextureTable::SetStreaming(size_t budget, size_t uploadPerFrame, uint32_t baseSide) {
		StreamBudget = budget;
		StreamUploadPerFrame = uploadPerFrame;
		StreamBaseSide = std::max(baseSide, 1u);
		// The built-in sheets came with the table, before anybody could set a budget. One that
		// is refused now stays whole.
		if (budget > 0 && Device != nullptr) (void)AddBuiltins();
		StreamPeak = HeldBytes();
	}

	TextureTable::StreamHandle TextureTable::StreamOf(const core::Name &name, core::Name owner) {
		StreamHandle handle;
		const auto found = Textures.find(TextureKey(name, owner));
		if (found != Textures.end() && found->second.Stream != nullptr) handle.Held = &found->second;
		return handle;
	}

	void TextureTable::RequestDetail(StreamHandle texture, float texelsPerPixel, float priority, float soon) {
		const uint32_t side = std::max(texture.Held->Width, texture.Held->Height);
		const auto levelOf = [&](float texels) {
			const float ratio = float(side) * texels;
			return ratio <= 1.0f ? 0u : static_cast<uint32_t>(std::floor(std::log2(ratio)));
		};
		const uint32_t level = levelOf(texelsPerPixel), later = std::min(level, levelOf(soon));
		auto &stream = *texture.Held->Stream;
		// The finest asked for this frame, or the first ask since the last.
		if (stream.LastRequested != StreamFrame) {
			stream.Wanted = level;
			stream.Soon = later;
			stream.Priority = priority;
		} else {
			stream.Wanted = std::min(stream.Wanted, level);
			stream.Soon = std::min(stream.Soon, later);
			stream.Priority = std::max(stream.Priority, priority);
		}
		stream.LastRequested = StreamFrame;
	}

	void TextureTable::Prewarm(const core::Name &name, core::Name owner, uint32_t level, uint32_t frames) {
		const auto found = Textures.find(TextureKey(name, owner));
		if (found == Textures.end() || found->second.Stream == nullptr) return;
		auto &stream = *found->second.Stream;
		stream.PrewarmLevel = level;
		stream.PrewarmUntil = StreamFrame + frames;
	}

	TextureTable::StreamState TextureTable::StreamingState(const core::Name &name, core::Name owner) const {
		const auto found = Textures.find(TextureKey(name, owner));
		if (found == Textures.end() || found->second.Stream == nullptr) return {};
		const auto &stream = *found->second.Stream;
		return {
			.Streamed = true,
			.Requested = stream.Wanted,
			.Resident = stream.Resident,
			.Base = stream.Base,
			.Levels = stream.Source->LevelCount(),
			.Fade = stream.Fade,
		};
	}

	TextureTable::StreamTotals TextureTable::StreamingTotals() const {
		StreamTotals totals{
			.Budget = StreamBudget,
			.Held = HeldBytes(),
			.Peak = StreamPeak,
			.UploadedLastFrame = StreamUploaded,
		};
		for (const auto &[key, entry] : Textures) {
			if (entry.Stream == nullptr) continue;
			++totals.Textures;
			if (entry.Stream->LastRequested + HOLD_FRAMES < StreamFrame) continue;
			++totals.Asked;
			totals.Waiting += entry.Stream->Resident > entry.Stream->Wanted ? 1 : 0;
		}
		return totals;
	}

	size_t TextureTable::HeldBytes() const {
		return UploadedBytes + IncomingBytes + RetiredBytes;
	}

	void TextureTable::Retire(SDL_GPUTexture *texture, size_t bytes) {
		if (texture == nullptr) return;
		Retired.push_back({StreamFrame, texture, bytes});
		RetiredBytes += bytes;
	}

	TextureTable::Entry::Streamed::~Streamed() {
		if (Incoming == nullptr || Table == nullptr) return;
		Table->IncomingBytes -= IncomingBytes;
		Table->Retire(Incoming, IncomingBytes);
	}

	void TextureTable::DropIncoming(Entry &entry) {
		if (entry.Stream == nullptr || entry.Stream->Incoming == nullptr) return;
		Retire(entry.Stream->Incoming, entry.Stream->IncomingBytes);
		IncomingBytes -= entry.Stream->IncomingBytes;
		entry.Stream->Incoming = nullptr;
		entry.Stream->IncomingBytes = 0;
	}

	SDL_GPUSampler *TextureTable::SamplerFor(const SDL_GPUTexture *texture, float bias) {
		const auto finer =
			static_cast<uint32_t>(std::lround(std::clamp(-bias * 4.0f, 0.0f, float(BIAS_STEPS))));
		const auto found = std::lower_bound(
			Fading.begin(), Fading.end(), texture, [](const auto &row, const SDL_GPUTexture *wanted) {
				return row.first < wanted;
			}
		);
		return MaterialSampler(found != Fading.end() && found->first == texture ? found->second : 0, finer);
	}

	SDL_GPUTexture *TextureTable::MakeStreamed(const Entry &entry, uint32_t firstLevel) const {
		const assets::TextureData &image = *entry.Stream->Source;
		const auto storage = detail::TextureStorageFor(entry.Format, entry.Layout);
		if (!storage) return nullptr;
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = storage->Format;
		info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width = assets::MipExtent(image.Width, firstLevel);
		info.height = assets::MipExtent(image.Height, firstLevel);
		info.layer_count_or_depth = 1;
		info.num_levels = image.LevelCount() - firstLevel;
		info.sample_count = SDL_GPU_SAMPLECOUNT_1;
		return gpu::CreateTexture(Device, &info, storage->Layout);
	}

	void TextureTable::SendStreaming(
		std::span<const StreamBand> bands, std::span<const StreamSwap> swaps, size_t bytes
	) {
		SDL_GPUTransferBuffer *transfer = nullptr;
		bool staged = true;
		if (bytes > 0) {
			ENGINE_PROFILE_CAT("texture stage", core::ProfileCategory::Assets);
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			info.size = static_cast<uint32_t>(bytes);
			transfer = gpu::CreateTransferBuffer(Device, &info);
			auto *mapped = transfer == nullptr
							   ? nullptr
							   : static_cast<std::byte *>(SDL_MapGPUTransferBuffer(Device, transfer, false));
			staged = mapped != nullptr;
			for (const StreamBand &band : bands) {
				if (!staged) break;
				const auto &stream = *band.Held->Stream;
				const assets::TextureData &image = *stream.Source;
				const auto &level =
					stream.IncomingLevel == 0 ? image.Pixels : image.Mips[stream.IncomingLevel - 1];
				// Bands are whole rows, of pixels or of blocks.
				const uint32_t unit = assets::BytesPerBlock(image.Format) != 0 ? 4 : 1;
				const auto row = static_cast<size_t>(assets::LevelBytes(
					image.Format, assets::MipExtent(image.Width, stream.IncomingLevel), unit
				));
				staged = detail::CopyPixelsForUpload(
					image.Format,
					*detail::TextureStorageFor(band.Held->Format, band.Held->Layout),
					std::span(level).subspan(row * (band.Row / unit), row * ((band.Rows + unit - 1) / unit)),
					std::span(mapped + band.Offset, band.Bytes)
				);
			}
			if (mapped != nullptr) SDL_UnmapGPUTransferBuffer(Device, transfer);
		}
		SDL_GPUCommandBuffer *command = staged ? SDL_AcquireGPUCommandBuffer(Device) : nullptr;
		if (command == nullptr) {
			if (transfer != nullptr) gpu::ReleaseTransferBuffer(Device, transfer);
			// The rows never went, so these levels start over.
			for (const StreamBand &band : bands)
				DropIncoming(*band.Held);
			for (const StreamSwap &swap : swaps)
				if (swap.Level > swap.Held->Stream->Resident) {
					Retire(swap.Texture, swap.Held->Stream->ChainBytes[swap.Level]);
					IncomingBytes -= swap.Held->Stream->ChainBytes[swap.Level];
				}
			return;
		}
		SubmissionRange timing(Device, command, "gpu texture streaming");
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		for (const StreamBand &band : bands) {
			const auto &stream = *band.Held->Stream;
			const uint32_t width = assets::MipExtent(band.Held->Width, stream.IncomingLevel);
			SDL_GPUTextureTransferInfo source{};
			source.transfer_buffer = transfer;
			source.offset = static_cast<uint32_t>(band.Offset);
			// A row of blocks is counted in the pixels it covers, whole blocks.
			const uint32_t edge = assets::BytesPerBlock(stream.Source->Format) != 0 ? 3u : 0u;
			source.pixels_per_row = (width + edge) & ~edge;
			source.rows_per_layer = (band.Rows + edge) & ~edge;
			SDL_GPUTextureRegion region{};
			region.texture = stream.Incoming;
			region.y = band.Row;
			region.w = width;
			region.h = band.Rows;
			region.d = 1;
			gpu::UploadTexture(copy, &source, &region, false, band.Bytes, "texture streaming");
			StreamUploaded += band.Bytes;
		}
		for (const StreamSwap &swap : swaps) {
			Entry &entry = *swap.Held;
			auto &stream = *entry.Stream;
			// The levels both chains have are already on the device.
			for (uint32_t level = std::max(swap.Level, stream.Resident); level < stream.ChainBytes.size();
				 ++level) {
				SDL_GPUTextureLocation from{}, to{};
				from.texture = entry.Texture;
				from.mip_level = level - stream.Resident;
				to.texture = swap.Texture;
				to.mip_level = level - swap.Level;
				SDL_CopyGPUTextureToTexture(
					copy,
					&from,
					&to,
					assets::MipExtent(entry.Width, level),
					assets::MipExtent(entry.Height, level),
					1,
					false
				);
			}
			const size_t chainBytes = stream.ChainBytes[swap.Level];
			Retire(entry.Texture, entry.Bytes);
			UploadedBytes = UploadedBytes - entry.Bytes + chainBytes;
			IncomingBytes -= chainBytes;
			entry.Texture = swap.Texture;
			entry.Bytes = chainBytes;
			if (entry.Content == 0) entry.Content = entry.Revision;
			entry.Revision = ++ContentGeneration;
			// What the picture showed before the swap is what it starts from after it.
			stream.Fade = std::max(stream.Fade + float(stream.Resident) - float(swap.Level), 0.0f);
			stream.Resident = swap.Level;
			stream.Incoming = nullptr;
			stream.IncomingBytes = 0;
		}
		SDL_EndGPUCopyPass(copy);
		timing.End();
		SDL_SubmitGPUCommandBuffer(command);
		if (transfer != nullptr) gpu::ReleaseTransferBuffer(Device, transfer);
	}

	void TextureTable::UpdateStreaming() {
		std::erase_if(Retired, [&](const RetiredTexture &retired) {
			if (retired.Frame + RETIRE_FRAMES > StreamFrame) return false;
			gpu::ReleaseTexture(Device, retired.Texture);
			RetiredBytes -= std::min(RetiredBytes, retired.Bytes);
			return true;
		});
		StreamUploaded = 0;
		Fading.clear();
		// With no budget too, since what whole textures hold is what a budget is chosen from.
		const auto report = [&](size_t waiting) {
			core::Metrics::Count("textures.streamed_bytes", double(StreamUploaded));
			core::Metrics::SetGauge("textures.streaming.budget_bytes", double(StreamBudget));
			core::Metrics::SetGauge("textures.streaming.held_bytes", double(HeldBytes()));
			core::Metrics::SetGauge("textures.streaming.waiting", double(waiting));
		};
		if (StreamBudget == 0 || Device == nullptr) {
			report(0);
			++StreamFrame;
			return;
		}
		ENGINE_PROFILE_CAT("texture streaming", core::ProfileCategory::Assets);

		std::vector<Entry *> entries;
		std::vector<detail::ResidencyItem> items;
		size_t fixed = 0;
		for (auto &[key, entry] : Textures) {
			if (entry.Stream == nullptr) {
				fixed += entry.Bytes;
				continue;
			}
			auto &stream = *entry.Stream;
			// Something drew it without saying how large, as an interface image or a particle does.
			// A surface has said so, unless its view could not ask.
			const bool touched = std::atomic_ref(stream.Touched).exchange(false, std::memory_order_relaxed);
			const bool worn = std::atomic_ref(stream.Worn).exchange(false, std::memory_order_relaxed);
			if (touched || (worn && stream.LastRequested + 1 < StreamFrame)) {
				stream.Wanted = stream.Soon = 0;
				stream.Priority = WHOLE_PRIORITY;
				stream.LastRequested = StreamFrame;
			}
			const bool warm = stream.PrewarmUntil >= StreamFrame;
			const bool viewed = stream.LastRequested + HOLD_FRAMES >= StreamFrame;
			const bool asked = warm || viewed;
			uint32_t wanted = viewed ? stream.Wanted : stream.Base;
			if (warm) wanted = std::min(wanted, stream.PrewarmLevel);
			entries.push_back(&entry);
			items.push_back({
				.ChainBytes = stream.ChainBytes,
				.Resident = stream.Resident,
				.Wanted = std::min(wanted, stream.Base),
				.Soon = std::min({wanted, viewed ? stream.Soon : stream.Base, stream.Base}),
				.Base = stream.Base,
				.Tail = stream.Tail,
				.Asked = asked,
				// A prewarmed texture outranks what views ask for.
				.Priority = warm ? std::max(stream.Priority, WARM_PRIORITY) : stream.Priority,
			});
		}
		(void)detail::PlanResidency(items, fixed, StreamBudget);
		std::vector<uint32_t> order(items.size());
		for (uint32_t index = 0; index < order.size(); ++index)
			order[index] = index;
		// What the picture lacks now goes before what it will need.
		std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
			const bool shortA = items[a].Resident > items[a].Wanted,
					   shortB = items[b].Resident > items[b].Wanted;
			return shortA != shortB ? shortA : items[a].Priority > items[b].Priority;
		});

		// The most that shrinking one chain takes while both are held.
		size_t shrink = 0;
		for (const Entry *entry : entries)
			shrink = std::max(shrink, entry->Bytes / 4);

		std::vector<StreamBand> bands;
		std::vector<StreamSwap> swaps;
		size_t staged = 0;
		const auto storageOf = [](const Entry &entry) {
			return *detail::TextureStorageFor(entry.Format, entry.Layout);
		};
		for (const uint32_t index : order) {
			Entry &entry = *entries[index];
			auto &stream = *entry.Stream;
			const auto &item = items[index];
			if (stream.Incoming != nullptr && item.Target > stream.IncomingLevel) DropIncoming(entry);

			// Coarser: blend down first, then keep the small end.
			const float goal = item.Target > stream.Resident ? float(item.Target - stream.Resident) : 0.0f;
			// Levels finer than any view reads go unseen, so only the rest blends.
			const uint32_t unread = item.Asked ? std::min(item.Wanted, item.Target) : item.Target;
			if (unread > stream.Resident)
				stream.Fade = std::max(stream.Fade, float(unread - stream.Resident));
			if (goal > 0 && stream.Fade >= goal) {
				const size_t bytes = stream.ChainBytes[item.Target];
				// Waits for room when something on its way is about to give some.
				if (HeldBytes() + bytes > StreamBudget && RetiredBytes + IncomingBytes > 0) continue;
				if (SDL_GPUTexture *smaller = MakeStreamed(entry, item.Target)) {
					IncomingBytes += bytes;
					swaps.push_back({&entry, smaller, item.Target});
				}
				continue;
			}
			const float away = std::abs(goal - stream.Fade), step = std::max(away, 1.0f) / FADE_FRAMES;
			stream.Fade =
				stream.Fade < goal ? std::min(goal, stream.Fade + step) : std::max(goal, stream.Fade - step);
			if (item.Target >= stream.Resident) continue;

			// Finer, one level at a time and only while the whole of it stays inside the budget.
			if (stream.Incoming == nullptr) {
				if (staged >= StreamUploadPerFrame) continue;
				const uint32_t level = stream.Resident - 1;
				const size_t bytes = stream.ChainBytes[level], limit = std::min(StreamBudget, MaximumBytes);
				// Beside the chain it replaces, and with room after that for any chain to shrink:
				// a full budget could not even let go.
				if (HeldBytes() + bytes > limit ||
					HeldBytes() + bytes - entry.Bytes + std::max(shrink, bytes / 4) > limit)
					continue;
				stream.Incoming = MakeStreamed(entry, level);
				if (stream.Incoming == nullptr) continue;
				stream.IncomingLevel = level;
				stream.IncomingBytes = bytes;
				stream.IncomingRow = 0;
				IncomingBytes += bytes;
			}
			const uint32_t height = assets::MipExtent(entry.Height, stream.IncomingLevel);
			const auto storage = storageOf(entry);
			// Rows of pixels, or of blocks four pixels high.
			const uint32_t unit = storage.BytesPerBlock != 0 ? 4 : 1;
			const auto rowBytes = static_cast<size_t>(
				storage.LevelBytes(assets::MipExtent(entry.Width, stream.IncomingLevel), unit)
			);
			// A copy starts at a whole pixel or block, 16 bytes at most.
			staged = (staged + 15) & ~size_t{15};
			// At least a row, so a row wider than the allowance still arrives.
			size_t rows = staged < StreamUploadPerFrame ? (StreamUploadPerFrame - staged) / rowBytes : 0;
			if (rows == 0 && staged == 0) rows = 1;
			rows = std::min<size_t>(rows, (height - stream.IncomingRow + unit - 1) / unit);
			if (rows == 0) continue;
			const uint32_t pixelRows = std::min(uint32_t(rows) * unit, height - stream.IncomingRow);
			bands.push_back({&entry, stream.IncomingRow, pixelRows, staged, rows * rowBytes});
			staged += rows * rowBytes;
			stream.IncomingRow += pixelRows;
			if (stream.IncomingRow == height)
				swaps.push_back({&entry, stream.Incoming, stream.IncomingLevel});
		}
		StreamPeak = std::max(StreamPeak, HeldBytes());
		if (!bands.empty() || !swaps.empty()) SendStreaming(bands, swaps, staged);

		size_t waiting = 0;
		for (Entry *entry : entries) {
			waiting += entry->Stream->Resident > std::min(entry->Stream->Wanted, entry->Stream->Base);
			const auto step = std::min(
				static_cast<uint32_t>(std::ceil(entry->Stream->Fade * float(FADE_STEPS))),
				FADE_STEPS * FADE_LEVELS
			);
			if (step > 0) Fading.emplace_back(entry->Texture, step);
		}
		std::sort(Fading.begin(), Fading.end());
		report(waiting);
		++StreamFrame;
	}
}
