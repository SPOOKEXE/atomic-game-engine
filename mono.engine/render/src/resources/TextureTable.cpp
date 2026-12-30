#include "diagnostics/GpuTransfers.hpp"
#include "diagnostics/SubmissionTimings.hpp"
#include "resources/GpuHeap.hpp"
#include "resources/TextureFormatSupport.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/assets/TextureBlocks.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/render/resources/DefaultTexture.hpp>
#include <engine/render/resources/MissingTexture.hpp>
#include <engine/render/resources/TextureTable.hpp>

#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <limits>
#include <new>
#include <optional>
#include <vector>

namespace engine::render {

	namespace {
		SDL_GPUSamplerCreateInfo SharedSamplerSettings() {
			SDL_GPUSamplerCreateInfo sampler{};
			sampler.min_filter = SDL_GPU_FILTER_LINEAR;
			sampler.mag_filter = SDL_GPU_FILTER_LINEAR;
			sampler.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;

			// Imported model coordinates may exceed one; repeat avoids edge smearing.
			sampler.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
			sampler.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
			sampler.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;

			// **`max_lod` is the field that turns the chain on**, and leaving it at
			// its zero-initialised value is the whole of how a mip chain gets built,
			// uploaded and never sampled: `mipmap_mode` has said LINEAR since v0.8,
			// and a clamp of zero pins every fetch to level zero regardless. The
			// bound is past `assets::MipLevelCount`'s largest answer, which is what
			// "as many levels as the texture has" is spelled as here - SDL takes a
			// LOD clamp rather than a level count, so a per-texture number would have
			// to be a per-texture sampler.
			sampler.min_lod = 0.0f;
			sampler.max_lod = 32.0f;
			return sampler;
		}

		std::optional<size_t>
		UploadedByteCount(const assets::TextureData &image, const std::optional<ChannelStorage> &storage) {
			if (!storage) return std::nullopt;
			uint64_t bytes = 0;
			for (uint32_t level = 0; level < image.LevelCount(); level++) {
				const uint64_t levelBytes = storage->LevelBytes(
					assets::MipExtent(image.Width, level), assets::MipExtent(image.Height, level)
				);
				if (levelBytes > std::numeric_limits<size_t>::max() - bytes) return std::nullopt;
				bytes += levelBytes;
			}
			return static_cast<size_t>(bytes);
		}
	}

	size_t TextureResidentBytes(const assets::TextureData &image) {
		const auto storage = detail::TextureStorageFor(image.Format, ScanChannels(image, image.Pixels));
		return UploadedByteCount(image, storage).value_or(0);
	}

	TextureTable::~TextureTable() {
		Shutdown();
	}

	SDL_GPUSampler *TextureTable::MaterialSampler(uint32_t fade, uint32_t bias) {
		const size_t index = size_t(fade) * (BIAS_STEPS + 1) + bias;
		if (index >= MaterialSamplers.size() || (index == 0 && MaterialAnisotropy == 1)) return SharedSampler;
		const std::atomic_ref slot(MaterialSamplers[index]);
		if (SDL_GPUSampler *held = slot.load(std::memory_order_acquire); held != nullptr) return held;
		SDL_GPUSamplerCreateInfo info = SharedSamplerSettings();
		info.min_lod = float(fade) / float(FADE_STEPS);
		info.mip_lod_bias = -0.25f * float(bias);
		info.enable_anisotropy = MaterialAnisotropy > 1;
		info.max_anisotropy = float(MaterialAnisotropy);
		SDL_GPUSampler *made = SDL_CreateGPUSampler(Device, &info);
		if (made == nullptr) return SharedSampler;
		// Two threads can make the same one; the second gives way.
		SDL_GPUSampler *before = nullptr;
		if (slot.compare_exchange_strong(before, made, std::memory_order_acq_rel)) return made;
		SDL_ReleaseGPUSampler(Device, made);
		return before;
	}

	void TextureTable::SetAnisotropy(uint32_t places) {
		places = std::clamp(places, 1u, MAXIMUM_ANISOTROPY);
		if (places == MaterialAnisotropy) return;
		MaterialAnisotropy = places;
		// The device keeps one until the frames that read through it are done.
		for (SDL_GPUSampler *&sampler : MaterialSamplers) {
			if (sampler != nullptr) SDL_ReleaseGPUSampler(Device, sampler);
			sampler = nullptr;
		}
	}

	bool TextureTable::Initialise(SDL_GPUDevice *device, bool retainSources, size_t maximumBytes) {
		Device = device;
		RetainSources = retainSources;
		MaximumBytes = maximumBytes == 0 ? MAXIMUM_BYTES : maximumBytes;
		if (Device == nullptr) {
			return false;
		}

		SDL_GPUSamplerCreateInfo sampler = SharedSamplerSettings();
		SharedSampler = SDL_CreateGPUSampler(Device, &sampler);
		if (SharedSampler == nullptr) {
			ENGINE_ERROR("texture table: sampler: {}", SDL_GetError());
			return false;
		}
		MaterialSamplers.assign(size_t(FADE_STEPS * FADE_LEVELS + 1) * (BIAS_STEPS + 1), nullptr);

		sampler.min_filter = SDL_GPU_FILTER_NEAREST;
		sampler.mag_filter = SDL_GPU_FILTER_NEAREST;
		sampler.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
		NearestSampler = SDL_CreateGPUSampler(Device, &sampler);
		if (NearestSampler == nullptr) {
			ENGINE_ERROR("texture table: pixel sampler: {}", SDL_GetError());
			return false;
		}

		// **Uploaded here rather than lazily**, so the first frame that draws an
		// untextured part costs a lookup and not a create-and-copy - and so a
		// device that cannot make a 64-pixel texture fails at start-up rather
		// than at the moment somebody selects a part.
		size_t defaultBytes = 0;
		const assets::TextureData defaultTexture = DefaultTexture();
		DefaultHandle = Upload(
			defaultTexture,
			defaultTexture.Pixels,
			*detail::DeviceStorageFor(
				Device, defaultTexture.Format, ScanChannels(defaultTexture, defaultTexture.Pixels)
			),
			"default",
			defaultBytes
		);
		if (DefaultHandle == nullptr) {
			return false;
		}

		// **And the marker beside it, for the same reason twice over.** It is
		// wanted at exactly the moment content is failing to arrive, which is
		// the worst moment to discover the device cannot make a texture.
		size_t missingBytes = 0;
		const assets::TextureData missingTexture = MissingTexture();
		MissingHandle = Upload(
			missingTexture,
			missingTexture.Pixels,
			*detail::DeviceStorageFor(
				Device, missingTexture.Format, ScanChannels(missingTexture, missingTexture.Pixels)
			),
			"missing",
			missingBytes
		);
		if (MissingHandle == nullptr) {
			return false;
		}

		// **The named built-ins, so that a sheet an author can *choose* is here
		// before any content is.** `MeshTable::Initialise` registers the six
		// built-in shapes for the same reason and in the same place: a name that
		// resolves without a store, a publish or a fetch is the only thing an
		// editor can offer on a machine that has none of the three.
		//
		// Registered as ordinary entries rather than as another special handle -
		// `engine.Checker` is content that happens to be generated, and a part
		// naming it takes the path every other texture takes.
		return AddBuiltins();
	}

	bool TextureTable::AddBuiltins() {
		// Kept, since every table wants the same ones and some take a while to make.
		static const auto sheets = [] {
			std::array<assets::TextureData, assets::BUILTIN_TEXTURE_COUNT> made;
			for (uint8_t index = 0; index < made.size(); index++)
				made[index] = assets::MakeBuiltin(static_cast<assets::BuiltinTexture>(index));
			return made;
		}();
		for (uint8_t index = 0; index < sheets.size(); index++) {
			const std::string_view text = assets::BuiltinName(static_cast<assets::BuiltinTexture>(index));
			const core::Name name(text);
			// One that is here already is only added again to become a streamed one.
			if (const auto held = Textures.find(TextureKey(name, {}));
				held != Textures.end() &&
				(held->second.Stream != nullptr ||
				 std::max(sheets[index].Width, sheets[index].Height) <= StreamBaseSide))
				continue;
			if (!Add(name, sheets[index])) {
				ENGINE_ERROR("texture table: built-in {} was refused", text);
				return false;
			}
		}
		return true;
	}

	void TextureTable::Shutdown() {
		for (auto &[key, entry] : Textures)
			DropIncoming(entry);
		for (const RetiredTexture &retired : Retired)
			if (Device != nullptr) gpu::ReleaseTexture(Device, retired.Texture);
		for (SDL_GPUSampler *sampler : MaterialSamplers)
			if (Device != nullptr && sampler != nullptr) SDL_ReleaseGPUSampler(Device, sampler);
		Retired.clear();
		MaterialSamplers.clear();
		Fading.clear();
		IncomingBytes = RetiredBytes = StreamPeak = 0;
		if (Device != nullptr) {
			AbandonBands();
			for (const auto &[name, entry] : Textures) {
				gpu::ReleaseTexture(Device, entry.Texture);
			}
			if (DefaultHandle != nullptr) {
				gpu::ReleaseTexture(Device, DefaultHandle);
			}
			if (MissingHandle != nullptr) {
				gpu::ReleaseTexture(Device, MissingHandle);
			}
			if (SharedSampler != nullptr) {
				SDL_ReleaseGPUSampler(Device, SharedSampler);
			}
			if (NearestSampler != nullptr) {
				SDL_ReleaseGPUSampler(Device, NearestSampler);
			}
		}

		Textures.clear();
		TimingGeneration++;
		Awaiting.clear();
		DefaultHandle = nullptr;
		MissingHandle = nullptr;
		SharedSampler = nullptr;
		NearestSampler = nullptr;
		UploadedBytes = 0;
		RetainedCopyBytes = 0;
		RetainSources = false;
		Device = nullptr;
	}

	SDL_GPUTexture *TextureTable::Upload(
		const assets::TextureData &image,
		std::span<const std::byte> base,
		const ChannelStorage &storage,
		std::string_view label,
		size_t &bytes,
		uint32_t firstLevel,
		uint32_t filledLevels
	) {
		ENGINE_PROFILE_CAT("texture upload", core::ProfileCategory::Assets);
		ENGINE_DELTA("render.textures.upload");
		const auto uploadSize = UploadedByteCount(image, storage);
		if (Device == nullptr || !uploadSize || *uploadSize > std::numeric_limits<uint32_t>::max() ||
			!detail::SupportsTextureFormat(Device, image.Format) || firstLevel >= image.LevelCount())
			return nullptr;
		const uint32_t levels = image.LevelCount() - firstLevel;
		size_t chainBytes = 0;
		for (uint32_t level = 0; level < levels; level++)
			chainBytes += static_cast<size_t>(storage.LevelBytes(
				assets::MipExtent(image.Width, firstLevel + level),
				assets::MipExtent(image.Height, firstLevel + level)
			));

		// **Every level staged back to back in one buffer**, so a chain costs one
		// transfer allocation and one copy pass rather than fifteen of each. The
		// offset walks it, which is the only reason `SDL_GPUTextureTransferInfo`
		// carries one. Packed rather than padded to D3D12's 512-byte placement
		// alignment: SDL's backend inserts a staging copy for a level that lands
		// unaligned, and paying that on the two or three smallest levels is
		// cheaper than the padding on every level of every texture.
		const size_t uploadBytes = chainBytes;

		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = storage.Format;
		info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width = assets::MipExtent(image.Width, firstLevel);
		info.height = assets::MipExtent(image.Height, firstLevel);
		info.layer_count_or_depth = 1;
		info.num_levels = std::max(levels, filledLevels);
		if (filledLevels > 1) info.usage |= SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
		info.sample_count = SDL_GPU_SAMPLECOUNT_1;

		SDL_GPUTexture *texture = gpu::CreateTexture(Device, &info, storage.Layout);
		if (texture == nullptr) {
			ENGINE_ERROR("texture table: {}: {}", label, SDL_GetError());
			return nullptr;
		}

		SDL_GPUTransferBufferCreateInfo transferInfo{};
		transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		transferInfo.size = static_cast<uint32_t>(uploadBytes);

		SDL_GPUTransferBuffer *transfer = gpu::CreateTransferBuffer(Device, &transferInfo);
		if (transfer == nullptr) {
			ENGINE_ERROR("texture table: transfer buffer: {}", SDL_GetError());
			gpu::ReleaseTexture(Device, texture);
			return nullptr;
		}

		// **Staged straight into the mapped transfer buffer**, one pass over the
		// pixels. Packed RGBA4 expands and repeated channels are left out on the
		// way; every other image is a plain copy.
		auto *mapped = static_cast<std::byte *>(SDL_MapGPUTransferBuffer(Device, transfer, false));
		bool staged = mapped != nullptr;
		{
			ENGINE_PROFILE_CAT("texture stage", core::ProfileCategory::Assets);
			size_t written = 0;
			for (uint32_t level = 0; staged && level < levels; level++) {
				const uint32_t chain = firstLevel + level;
				const std::span<const std::byte> source = chain == 0 ? base : image.Mips[chain - 1];
				const size_t destinationBytes = static_cast<size_t>(storage.LevelBytes(
					assets::MipExtent(image.Width, chain), assets::MipExtent(image.Height, chain)
				));
				staged = detail::CopyPixelsForUpload(
					image.Format, storage, source, std::span(mapped + written, destinationBytes)
				);
				written += destinationBytes;
			}
		}
		if (mapped != nullptr) SDL_UnmapGPUTransferBuffer(Device, transfer);
		if (!staged) {
			gpu::ReleaseTransferBuffer(Device, transfer);
			gpu::ReleaseTexture(Device, texture);
			return nullptr;
		}

		SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(Device);
		SubmissionRange timing(Device, command, "gpu texture upload");
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);

		size_t offset = 0;
		for (uint32_t level = 0; level < levels; level++) {
			const uint32_t width = assets::MipExtent(image.Width, firstLevel + level);
			const uint32_t height = assets::MipExtent(image.Height, firstLevel + level);

			SDL_GPUTextureTransferInfo source{};
			source.transfer_buffer = transfer;
			source.offset = static_cast<uint32_t>(offset);
			// A row of blocks is counted in the pixels it covers, whole blocks.
			const uint32_t edge = storage.BytesPerBlock != 0 ? 3u : 0u;
			source.pixels_per_row = (width + edge) & ~edge;
			source.rows_per_layer = (height + edge) & ~edge;

			SDL_GPUTextureRegion region{};
			region.texture = texture;
			region.mip_level = level;
			region.w = width;
			region.h = height;
			region.d = 1;

			gpu::UploadTexture(
				copy, &source, &region, false, storage.LevelBytes(width, height), "texture mips"
			);
			offset += static_cast<size_t>(storage.LevelBytes(width, height));
		}

		SDL_EndGPUCopyPass(copy);
		if (filledLevels > 1) SDL_GenerateMipmapsForGPUTexture(command, texture);
		timing.End();
		SDL_SubmitGPUCommandBuffer(command);
		gpu::ReleaseTransferBuffer(Device, transfer);

		bytes = filledLevels > 1
					? static_cast<size_t>(storage.ChainBytes(image.Width, image.Height, filledLevels))
					: uploadBytes;
		return texture;
	}

	TextureTable::Entry TextureTable::Describe(
		SDL_GPUTexture *texture,
		size_t bytes,
		const assets::TextureData &image,
		const core::ChannelLayout &layout,
		std::span<const std::byte> source,
		bool retainSource
	) {
		// **One description, because there are two call sites.** `Add` replaces
		// an entry or inserts one, and two aggregate initialisers is two places
		// to forget a field - which is exactly how the sheet layout would go
		// missing on a *replaced* texture only, so an animation would play until
		// a publisher re-published it and then stop.
		Entry entry{
			.Texture = texture,
			.Bytes = bytes,
			.Revision = 0,
			.Width = image.Width,
			.Height = image.Height,
			.Format = image.Format,
			.Layout = layout,
			.FlipbookSide = image.FlipbookSide,
			.FlipbookFrames = image.FlipbookFrames,
			.FlipbookFrameRate = image.FlipbookFrameRate,
			.FlipbookFrameDurations = image.FlipbookFrameDurations,
			.FlipbookCumulativeEnds = {},
			.CellRead = false,
			.Mean = {},
			.SourcePixels = {},
			.CopyStatus = TextureCopyStatus::Unsupported,
			.Stream = {},
		};
		entry.FlipbookCumulativeEnds.reserve(image.FlipbookFrameDurations.size());
		float elapsed = 0.0f;
		for (float duration : image.FlipbookFrameDurations) {
			elapsed += duration;
			entry.FlipbookCumulativeEnds.push_back(elapsed);
		}
		entry.Mean = Average(image.Format, image.Width, image.Height, source);
		if (retainSource) {
			entry.SourcePixels.assign(source.begin(), source.end());
			entry.CopyStatus = TextureCopyStatus::Copied;
		}
		return entry;
	}

	FlipbookCell TextureTable::CellOf(const core::Name &name, double seconds, core::Name owner) const {
		if (!name.IsValid()) {
			return {};
		}
		const auto found = Textures.find(TextureKey(name, owner));
		if (found == Textures.end()) {
			return {};
		}
		const Entry &entry = found->second;
		if (std::atomic_ref read(entry.CellRead); !read.load(std::memory_order_relaxed))
			read.store(true, std::memory_order_relaxed);
		return entry.FlipbookCumulativeEnds.empty()
				   ? FlipbookCellAt(
						 entry.FlipbookSide, entry.FlipbookFrames, entry.FlipbookFrameRate, seconds
					 )
				   : FlipbookCellAt(entry.FlipbookSide, entry.FlipbookCumulativeEnds, seconds);
	}

	std::span<const float> TextureTable::TimingOf(const core::Name &name, core::Name owner) const {
		if (!name.IsValid()) return {};
		const auto found = Textures.find(TextureKey(name, owner));
		return found == Textures.end() ? std::span<const float>{}
									   : std::span<const float>(found->second.FlipbookCumulativeEnds);
	}

	uint64_t TextureTable::AnimationSignature(double seconds, bool drawnOnly) const {
		uint64_t signature = 0;
		for (const auto &[name, entry] : Textures) {
			if (entry.FlipbookSide <= 1 || entry.FlipbookFrames <= 1) {
				continue;
			}
			if (drawnOnly && !std::atomic_ref(entry.CellRead).load(std::memory_order_relaxed)) {
				continue;
			}

			const uint64_t frame =
				entry.FlipbookCumulativeEnds.empty()
					? FlipbookFrameAt(entry.FlipbookFrames, entry.FlipbookFrameRate, seconds)
					: FlipbookFrameAt(entry.FlipbookCumulativeEnds, seconds);
			const uint64_t word = (name * 0x9E3779B97F4A7C15ull) ^ frame;
			// Commutative because the catalogue is an unordered map. The name is
			// part of every term, so two sheets on the same frame remain distinct.
			signature ^= word * 0x9E3779B97F4A7C15ull + 0xD6E8FEB86659FD93ull;
		}
		return signature;
	}

	bool TextureTable::Add(const core::Name &name, const assets::TextureData &image, core::Name owner) {
		if (Device == nullptr || !name.IsValid() || !image.IsValid()) {
			return false;
		}
		// A device that cannot sample these blocks still draws the picture. It
		// costs the memory the blocks saved, so delivery offers each device the
		// blocks it has and this is the fallback.
		if (assets::BytesPerBlock(image.Format) != 0 &&
			!detail::SupportsTextureFormat(Device, image.Format)) {
			assets::TextureData decoded;
			return assets::DecodeBlocks(image, decoded) &&
				   AddFrom(name, decoded, decoded.Pixels, ScanChannels(decoded, decoded.Pixels), owner);
		}
		return AddFrom(name, image, image.Pixels, ScanChannels(image, image.Pixels), owner);
	}

	bool TextureTable::AddBorrowed(
		const core::Name &name,
		const assets::TextureData &shape,
		std::span<const std::byte> pixels,
		core::Name owner
	) {
		const uint32_t stride = assets::BytesPerPixel(shape.Format);
		if (Device == nullptr || !name.IsValid() || shape.Width == 0 || shape.Height == 0 || stride == 0 ||
			!shape.Pixels.empty() || !shape.Mips.empty() || shape.FlipbookSide != 0 ||
			shape.FlipbookFrames != 0 || !shape.FlipbookFrameDurations.empty() ||
			uint64_t(shape.Width) * shape.Height * stride != pixels.size())
			return false;
		const auto storage = detail::DeviceStorageFor(Device, shape.Format, {});
		if (!storage) return false;
		return AddFrom(
			name, shape, pixels, {}, owner, detail::FilledLevels(Device, *storage, shape.Width, shape.Height)
		);
	}

	bool TextureTable::Refill(
		const core::Name &name,
		const assets::TextureData &shape,
		std::span<const std::byte> pixels,
		core::Name owner
	) {
		const auto found = Textures.find(TextureKey(name, owner));
		// An entry `Add` narrowed has other bytes than this and is made again.
		const auto storage = detail::TextureStorageFor(shape.Format);
		const size_t bytes =
			storage ? size_t(shape.Width) * shape.Height * storage->BytesPerPixel : size_t{0};
		const uint32_t levels = Device != nullptr && storage
									? detail::FilledLevels(Device, *storage, shape.Width, shape.Height)
									: 1;
		if (Device == nullptr || found == Textures.end() || !storage || found->second.Width != shape.Width ||
			found->second.Height != shape.Height || found->second.Format != shape.Format ||
			found->second.Bytes != storage->ChainBytes(shape.Width, shape.Height, levels) ||
			found->second.Stream != nullptr || !found->second.SourcePixels.empty() || !shape.Mips.empty() ||
			uint64_t(shape.Width) * shape.Height * assets::BytesPerPixel(shape.Format) != pixels.size()) {
			return AddBorrowed(name, shape, pixels, owner);
		}

		ENGINE_PROFILE_CAT("texture refill", core::ProfileCategory::Assets);
		ENGINE_DELTA("render.textures.refill");
		SDL_GPUTransferBufferCreateInfo transferInfo{};
		transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		transferInfo.size = static_cast<uint32_t>(bytes);
		SDL_GPUTransferBuffer *transfer = gpu::CreateTransferBuffer(Device, &transferInfo);
		if (transfer == nullptr) return false;
		auto *mapped = static_cast<std::byte *>(SDL_MapGPUTransferBuffer(Device, transfer, false));
		const bool staged =
			mapped != nullptr &&
			detail::CopyPixelsForUpload(shape.Format, *storage, pixels, std::span(mapped, bytes));
		if (mapped != nullptr) SDL_UnmapGPUTransferBuffer(Device, transfer);
		if (!staged) {
			gpu::ReleaseTransferBuffer(Device, transfer);
			return false;
		}

		SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(Device);
		SubmissionRange timing(Device, command, "gpu texture refill");
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		SDL_GPUTextureTransferInfo source{};
		source.transfer_buffer = transfer;
		source.pixels_per_row = shape.Width;
		source.rows_per_layer = shape.Height;
		SDL_GPUTextureRegion region{};
		region.texture = found->second.Texture;
		region.w = shape.Width;
		region.h = shape.Height;
		region.d = 1;
		// Cycled, because a frame in flight may still sample the last picture. That gives every
		// level new memory, so the smaller ones are filled again too.
		gpu::UploadTexture(copy, &source, &region, true, bytes, "texture refill");
		SDL_EndGPUCopyPass(copy);
		if (levels > 1) SDL_GenerateMipmapsForGPUTexture(command, found->second.Texture);
		timing.End();
		SDL_SubmitGPUCommandBuffer(command);
		gpu::ReleaseTransferBuffer(Device, transfer);
		found->second.Mean = Average(shape.Format, shape.Width, shape.Height, pixels);
		found->second.Revision = ++ContentGeneration;
		found->second.Content = 0;
		return true;
	}

	bool TextureTable::AddFrom(
		const core::Name &name,
		const assets::TextureData &image,
		std::span<const std::byte> base,
		const core::ChannelLayout &layout,
		core::Name owner,
		uint32_t filledLevels
	) {
		// The chain counts against the ceiling too - it is a third of a texture's
		// device memory, and a pre-check that ignored it would let a full table
		// take an upload it then could not afford.
		const auto storage = detail::DeviceStorageFor(Device, image.Format, layout);
		const auto uploadSize = UploadedByteCount(image, storage);
		if (!uploadSize || !detail::SupportsTextureFormat(Device, image.Format)) return false;
		const size_t bytes =
			filledLevels > 1
				? static_cast<size_t>(storage->ChainBytes(image.Width, image.Height, filledLevels))
				: *uploadSize;
		const auto existing = Textures.find(TextureKey(name, owner));
		const size_t oldBytes =
			existing == Textures.end() ? 0 : std::min(UploadedBytes, existing->second.Bytes);
		const size_t residentBytes = UploadedBytes - oldBytes;
		// The old handle stays alive until upload succeeds, but it should not consume
		// the steady-state budget for its own replacement.
		if (residentBytes > MaximumBytes || bytes > MaximumBytes - residentBytes) {
			ENGINE_WARN("texture table: full, refusing {}", name.Text());
			return false;
		}
		const size_t oldCopyBytes = existing == Textures.end() ? 0 : existing->second.SourcePixels.size();
		const bool sourceTooLarge = base.size() > MAXIMUM_COPY_BYTES;
		const bool retainedOverLimit =
			base.size() > MAXIMUM_RETAINED_COPY_BYTES - (RetainedCopyBytes - oldCopyBytes);

		// A streamed texture starts at its base level and keeps its chain here.
		uint32_t firstLevel = 0;
		const bool streams = StreamBudget > 0 && image.LevelCount() > 1 &&
							 std::max(image.Width, image.Height) > StreamBaseSide;
		if (streams)
			while (firstLevel + 1 < image.LevelCount() &&
				   std::max(
					   assets::MipExtent(image.Width, firstLevel), assets::MipExtent(image.Height, firstLevel)
				   ) > StreamBaseSide)
				++firstLevel;
		size_t uploadBytes = 0;
		SDL_GPUTexture *texture =
			Upload(image, base, *storage, name.Text(), uploadBytes, firstLevel, filledLevels);
		if (texture == nullptr) {
			return false;
		}

		// A stream keeps the whole chain, so `Copy` reads the base level from there.
		const bool retainSource = RetainSources && !sourceTooLarge && !retainedOverLimit && !streams;
		Entry prepared;
		Entry *destination = existing == Textures.end() ? nullptr : &existing->second;
		try {
			prepared = Describe(texture, uploadBytes, image, storage->Layout, base, retainSource);
			if (destination == nullptr)
				destination = &Textures.try_emplace(TextureKey(name, owner)).first->second;
		} catch (const std::bad_alloc &) {
			gpu::ReleaseTexture(Device, texture);
			return false;
		}
		if (!RetainSources)
			prepared.CopyStatus = TextureCopyStatus::Unsupported;
		else if (sourceTooLarge)
			prepared.CopyStatus = TextureCopyStatus::OverLimit;
		else if (streams)
			prepared.CopyStatus = TextureCopyStatus::Copied;
		else if (retainedOverLimit)
			prepared.CopyStatus = TextureCopyStatus::Unsupported;

		// Build timing, source copies and the map slot before retiring accepted content.
		// Moving the prepared vectors cannot allocate, so a refusal leaves the old entry intact.
		if (streams) {
			auto stream = std::make_shared<Entry::Streamed>();
			stream->Source = std::make_shared<const assets::TextureData>(image);
			stream->Base = stream->Resident = stream->Wanted = firstLevel;
			stream->Table = this;
			stream->ChainBytes.resize(image.LevelCount());
			size_t chain = 0;
			for (uint32_t level = image.LevelCount(); level-- > 0;) {
				chain += static_cast<size_t>(storage->LevelBytes(
					assets::MipExtent(image.Width, level), assets::MipExtent(image.Height, level)
				));
				stream->ChainBytes[level] = chain;
			}
			// An eighth of the base on each side still tells one material from another.
			stream->Tail = std::min(firstLevel + 3, image.LevelCount() - 1);
			prepared.Stream = std::move(stream);
		}
		if (destination->Texture != nullptr) gpu::ReleaseTexture(Device, destination->Texture);
		*destination = std::move(prepared);
		destination->Revision = ++ContentGeneration;
		UploadedBytes -= oldBytes;
		RetainedCopyBytes -= oldCopyBytes;
		RetainedCopyBytes += destination->SourcePixels.size();

		UploadedBytes += uploadBytes;

		// Arrived, so nothing is coming for it any more. Done here rather than
		// left to the caller because there is no path where a registered
		// texture is still in flight, and a rule the type enforces is one no
		// host can forget.
		Awaiting.erase(TextureKey(name, owner));
		TimingGeneration++;
		return true;
	}

	void TextureTable::AbandonBands() {
		if (Bands.Texture != nullptr) gpu::ReleaseTexture(Device, Bands.Texture);
		Bands = {};
	}

	TextureBandStatus TextureTable::AddBand(
		const core::Name &name,
		const assets::TextureData &image,
		size_t bandBytes,
		core::Name owner,
		const core::ChannelLayout &layout
	) {
		if (Device == nullptr) return TextureBandStatus::Refused;
		const auto storage = detail::DeviceStorageFor(Device, image.Format, layout);
		const auto size = UploadedByteCount(image, storage);
		if (!name.IsValid() || !image.IsValid() || !size || image.LevelCount() != 1 ||
			Textures.contains(TextureKey(name, owner)) ||
			!detail::SupportsTextureFormat(Device, image.Format))
			return TextureBandStatus::Refused;
		const uint64_t key = TextureKey(name, owner);
		if (Bands.Key != key || Bands.Width != image.Width || Bands.Height != image.Height) AbandonBands();
		if (UploadedBytes > MaximumBytes || *size > MaximumBytes - UploadedBytes) {
			AbandonBands();
			return TextureBandStatus::Refused;
		}
		if (Bands.Texture == nullptr) {
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D;
			info.format = storage->Format;
			info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
			info.width = image.Width;
			info.height = image.Height;
			info.layer_count_or_depth = 1;
			info.num_levels = 1;
			info.sample_count = SDL_GPU_SAMPLECOUNT_1;
			Bands = {key, gpu::CreateTexture(Device, &info, storage->Layout), 0, image.Width, image.Height};
			if (Bands.Texture == nullptr) {
				Bands = {};
				return TextureBandStatus::Refused;
			}
		}
		// A band is whole rows, of pixels or of blocks.
		const uint32_t unit = storage->BytesPerBlock != 0 ? 4 : 1;
		const size_t rowBytes = static_cast<size_t>(storage->LevelBytes(image.Width, unit));
		const size_t sourceRow = static_cast<size_t>(assets::LevelBytes(image.Format, image.Width, unit));
		const uint32_t firstRow = Bands.Row / unit;
		const auto rows = static_cast<uint32_t>(std::min<size_t>(
			std::max<size_t>(1, bandBytes / rowBytes), (image.Height + unit - 1) / unit - firstRow
		));
		const uint32_t pixelRows = std::min(rows * unit, image.Height - Bands.Row);
		SDL_GPUTransferBufferCreateInfo transferInfo{};
		transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		transferInfo.size = static_cast<uint32_t>(rowBytes * rows);
		SDL_GPUTransferBuffer *transfer = gpu::CreateTransferBuffer(Device, &transferInfo);
		auto *mapped = transfer == nullptr
						   ? nullptr
						   : static_cast<std::byte *>(SDL_MapGPUTransferBuffer(Device, transfer, false));
		bool copied =
			mapped != nullptr && detail::CopyPixelsForUpload(
									 image.Format,
									 *storage,
									 std::span(image.Pixels).subspan(sourceRow * firstRow, sourceRow * rows),
									 std::span(mapped, rowBytes * rows)
								 );
		if (mapped != nullptr) SDL_UnmapGPUTransferBuffer(Device, transfer);
		SDL_GPUCommandBuffer *command = copied ? SDL_AcquireGPUCommandBuffer(Device) : nullptr;
		if (command != nullptr) {
			SubmissionRange timing(Device, command, "gpu texture upload");
			SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
			SDL_GPUTextureTransferInfo source{};
			source.transfer_buffer = transfer;
			source.pixels_per_row = (image.Width + unit - 1) / unit * unit;
			source.rows_per_layer = rows * unit;
			SDL_GPUTextureRegion region{};
			region.texture = Bands.Texture;
			region.y = Bands.Row;
			region.w = image.Width;
			region.h = pixelRows;
			region.d = 1;
			gpu::UploadTexture(
				copy, &source, &region, false, static_cast<uint64_t>(rowBytes) * rows, "texture bands"
			);
			SDL_EndGPUCopyPass(copy);
			timing.End();
			copied = SDL_SubmitGPUCommandBuffer(command);
		}
		if (transfer != nullptr) gpu::ReleaseTransferBuffer(Device, transfer);
		if (command == nullptr || !copied) {
			AbandonBands();
			return TextureBandStatus::Refused;
		}
		Bands.Row += pixelRows;
		if (Bands.Row < image.Height) return TextureBandStatus::Partial;
		try {
			Entry entry = Describe(Bands.Texture, *size, image, storage->Layout, image.Pixels, false);
			entry.Revision = ++ContentGeneration;
			Textures.insert_or_assign(key, std::move(entry));
		} catch (const std::bad_alloc &) {
			AbandonBands();
			return TextureBandStatus::Refused;
		}
		Bands = {};
		UploadedBytes += *size;
		Awaiting.erase(key);
		TimingGeneration++;
		return TextureBandStatus::Added;
	}

	bool TextureTable::AddBatch(std::span<const TextureBatchImage> images, core::Name owner) {
		if (Device == nullptr || images.empty() || images.size() > 6) return false;
		struct Pending {
			uint64_t Key = 0;
			SDL_GPUTexture *Texture = nullptr;
			Entry Prepared;
			ChannelStorage Storage;
			bool Inserted = false;
		};
		std::array<Pending, 6> pending{};
		size_t residentBytes = UploadedBytes;
		size_t retainedBytes = RetainedCopyBytes;
		for (size_t index = 0; index < images.size(); ++index) {
			const TextureBatchImage &item = images[index];
			if (!item.Name.IsValid() || item.Image == nullptr || !item.Image->IsValid() ||
				!detail::SupportsTextureFormat(Device, item.Image->Format))
				return false;
			pending[index].Storage = *detail::DeviceStorageFor(
				Device, item.Image->Format, ScanChannels(*item.Image, item.Image->Pixels)
			);
			pending[index].Key = TextureKey(item.Name, owner);
			for (size_t earlier = 0; earlier < index; ++earlier)
				if (pending[earlier].Key == pending[index].Key) return false;
			const auto existing = Textures.find(pending[index].Key);
			if (existing != Textures.end()) {
				residentBytes -= std::min(residentBytes, existing->second.Bytes);
				retainedBytes -= std::min(retainedBytes, existing->second.SourcePixels.size());
			}
		}
		size_t newBytes = 0;
		for (size_t index = 0; index < images.size(); ++index) {
			const auto uploaded = UploadedByteCount(*images[index].Image, pending[index].Storage);
			if (!uploaded) return false;
			const size_t bytes = *uploaded;
			if (residentBytes > MaximumBytes || newBytes > MaximumBytes - residentBytes ||
				bytes > MaximumBytes - residentBytes - newBytes)
				return false;
			newBytes += bytes;
		}

		const auto cleanup = [&] {
			for (size_t index = 0; index < images.size(); ++index) {
				if (pending[index].Texture != nullptr) gpu::ReleaseTexture(Device, pending[index].Texture);
				if (pending[index].Inserted) Textures.erase(pending[index].Key);
			}
		};
		try {
			Textures.reserve(Textures.size() + images.size());
			for (size_t index = 0; index < images.size(); ++index)
				pending[index].Inserted = Textures.try_emplace(pending[index].Key).second;
		} catch (const std::bad_alloc &) {
			cleanup();
			return false;
		}

		size_t newRetainedBytes = 0;
		for (size_t index = 0; index < images.size(); ++index) {
			const auto &image = *images[index].Image;
			size_t uploadBytes = 0;
			pending[index].Texture =
				Upload(image, image.Pixels, pending[index].Storage, images[index].Name.Text(), uploadBytes);
			if (pending[index].Texture == nullptr) {
				cleanup();
				return false;
			}
			const bool sourceTooLarge = image.Pixels.size() > MAXIMUM_COPY_BYTES;
			const bool retainedOverLimit =
				image.Pixels.size() > MAXIMUM_RETAINED_COPY_BYTES - retainedBytes - newRetainedBytes;
			const bool retainSource = RetainSources && !sourceTooLarge && !retainedOverLimit;
			try {
				pending[index].Prepared = Describe(
					pending[index].Texture,
					uploadBytes,
					image,
					pending[index].Storage.Layout,
					image.Pixels,
					retainSource
				);
			} catch (const std::bad_alloc &) {
				cleanup();
				return false;
			}
			if (!RetainSources)
				pending[index].Prepared.CopyStatus = TextureCopyStatus::Unsupported;
			else if (sourceTooLarge)
				pending[index].Prepared.CopyStatus = TextureCopyStatus::OverLimit;
			else if (retainedOverLimit)
				pending[index].Prepared.CopyStatus = TextureCopyStatus::Unsupported;
			else
				newRetainedBytes += pending[index].Prepared.SourcePixels.size();
		}
		for (size_t index = 0; index < images.size(); ++index) {
			Entry &old = Textures.find(pending[index].Key)->second;
			if (old.Texture != nullptr) gpu::ReleaseTexture(Device, old.Texture);
			old = std::move(pending[index].Prepared);
			old.Revision = ++ContentGeneration;
			pending[index].Texture = nullptr;
			Awaiting.erase(pending[index].Key);
		}
		UploadedBytes = residentBytes + newBytes;
		RetainedCopyBytes = retainedBytes + newRetainedBytes;
		TimingGeneration++;
		return true;
	}

	namespace {
		// Read first: many threads mark one texture, and a store takes the line from all of them.
		void MarkRead(bool &mark) {
			if (std::atomic_ref shared(mark); !shared.load(std::memory_order_relaxed))
				shared.store(true, std::memory_order_relaxed);
		}
	}

	SDL_GPUTexture *TextureTable::Find(const core::Name &name, core::Name owner) const {
		if (!name.IsValid()) {
			return nullptr;
		}
		const auto found = Textures.find(TextureKey(name, owner));
		if (found == Textures.end()) return nullptr;
		if (const auto &stream = found->second.Stream; stream != nullptr) MarkRead(stream->Touched);
		NoteRead(found->second);
		return found->second.Texture;
	}

	SDL_GPUTexture *TextureTable::FindForHost(const core::Name &name, core::Name owner) const {
		if (!name.IsValid()) return nullptr;
		const auto found = Textures.find(TextureKey(name, owner));
		if (found == Textures.end()) return nullptr;
		if (const auto &stream = found->second.Stream; stream != nullptr) MarkRead(stream->Touched);
		return found->second.Texture;
	}

	void TextureTable::WatchReads(const core::Name &name, core::Name owner, uint64_t mark) {
		if (const auto found = Textures.find(TextureKey(name, owner)); found != Textures.end())
			found->second.Watched = mark;
	}

	uint64_t TextureTable::TakeWatchedReads() {
		return std::atomic_ref(Reads).exchange(0, std::memory_order_relaxed);
	}

	void TextureTable::NoteRead(const Entry &entry) const {
		if (entry.Watched != 0) std::atomic_ref(Reads).fetch_or(entry.Watched, std::memory_order_relaxed);
	}

	SDL_GPUTexture *TextureTable::FindWorn(const core::Name &name, core::Name owner) const {
		if (!name.IsValid()) return nullptr;
		const auto found = Textures.find(TextureKey(name, owner));
		if (found == Textures.end()) return nullptr;
		if (const auto &stream = found->second.Stream; stream != nullptr) MarkRead(stream->Worn);
		NoteRead(found->second);
		return found->second.Texture;
	}

	SDL_GPUTexture *TextureTable::Peek(const core::Name &name, core::Name owner) const {
		if (!name.IsValid()) return nullptr;
		const auto found = Textures.find(TextureKey(name, owner));
		return found == Textures.end() ? nullptr : found->second.Texture;
	}

	bool
	TextureTable::SizeOf(const core::Name &name, uint32_t &width, uint32_t &height, core::Name owner) const {
		if (!name.IsValid()) {
			return false;
		}
		const auto found = Textures.find(TextureKey(name, owner));
		if (found == Textures.end()) {
			return false;
		}
		width = found->second.Width;
		height = found->second.Height;
		return true;
	}

	bool
	TextureTable::FormatOf(const core::Name &name, assets::TextureFormat &format, core::Name owner) const {
		if (!name.IsValid()) return false;
		const auto found = Textures.find(TextureKey(name, owner));
		if (found == Textures.end()) return false;
		format = found->second.Format;
		return true;
	}

	uint64_t TextureTable::SRGBTextures(std::vector<const void *> &out, uint64_t seen) const {
		// A level that streams in replaces the texture and moves the second one only.
		const uint64_t now = TimingGeneration + ContentGeneration;
		if (now == seen) return now;
		out.clear();
		for (const auto &[key, entry] : Textures)
			if (entry.Texture != nullptr && assets::IsSRGB(entry.Format)) out.push_back(entry.Texture);
		return now;
	}

	core::ChannelLayout TextureTable::LayoutOf(const core::Name &name, core::Name owner) const {
		if (!name.IsValid()) return {};
		const auto found = Textures.find(TextureKey(name, owner));
		return found == Textures.end() ? core::ChannelLayout{} : found->second.Layout;
	}

	uint64_t TextureTable::RevisionOf(const core::Name &name, core::Name owner) const {
		if (!name.IsValid()) return 0;
		const auto found = Textures.find(TextureKey(name, owner));
		return found == Textures.end() ? 0 : found->second.Revision;
	}

	uint64_t TextureTable::ContentRevisionOf(const core::Name &name, core::Name owner) const {
		if (!name.IsValid()) return 0;
		const auto found = Textures.find(TextureKey(name, owner));
		if (found == Textures.end()) return 0;
		return found->second.Content != 0 ? found->second.Content : found->second.Revision;
	}

	TextureCopyStatus TextureTable::Copy(
		const core::Name &name, assets::TextureData &out, size_t byteLimit, core::Name owner
	) const {
		if (!name.IsValid()) return TextureCopyStatus::Missing;
		const auto found = Textures.find(TextureKey(name, owner));
		if (found == Textures.end()) return TextureCopyStatus::Missing;
		const Entry &entry = found->second;
		if (entry.CopyStatus != TextureCopyStatus::Copied) return entry.CopyStatus;
		const std::vector<std::byte> &source =
			entry.Stream != nullptr ? entry.Stream->Source->Pixels : entry.SourcePixels;
		if (source.size() > byteLimit) return TextureCopyStatus::OverLimit;
		assets::TextureData copied;
		copied.Width = entry.Width;
		copied.Height = entry.Height;
		copied.Format = entry.Format;
		copied.Pixels = source;
		copied.FlipbookSide = entry.FlipbookSide;
		copied.FlipbookFrames = entry.FlipbookFrames;
		copied.FlipbookFrameRate = entry.FlipbookFrameRate;
		copied.FlipbookFrameDurations = entry.FlipbookFrameDurations;
		if (!copied.IsValid()) return TextureCopyStatus::Invalid;
		out = std::move(copied);
		return TextureCopyStatus::Copied;
	}

	std::optional<glm::vec4> TextureTable::MeanOf(const core::Name &name, core::Name owner) const {
		if (!name.IsValid()) {
			static const std::optional<glm::vec4> SHEET = [] {
				const assets::TextureData &sheet = DefaultTexture();
				return Average(sheet.Format, sheet.Width, sheet.Height, sheet.Pixels);
			}();
			return SHEET;
		}
		const auto found = Textures.find(TextureKey(name, owner));
		return found == Textures.end() ? std::nullopt : found->second.Mean;
	}

	std::optional<glm::vec4> TextureTable::Average(
		assets::TextureFormat format, uint32_t width, uint32_t height, std::span<const std::byte> pixels
	) {
		const bool curved = format == assets::TextureFormat::RGBA8,
				   single = format == assets::TextureFormat::R8;
		if (!curved && !single && format != assets::TextureFormat::RGBA8_LINEAR) return {};
		const size_t stride = single ? 1 : 4;
		if (width == 0 || height == 0 || pixels.size() < size_t(width) * height * stride) return {};
		static const std::array<float, 256> LINEAR = [] {
			std::array<float, 256> values{};
			for (size_t level = 0; level < values.size(); ++level) {
				const double value = double(level) / 255.0;
				values[level] =
					float(value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4));
			}
			return values;
		}();
		constexpr uint32_t MOST = 64;
		const uint32_t columns = std::min(width, MOST), rows = std::min(height, MOST);
		glm::dvec4 sum(0.0);
		for (uint32_t row = 0; row < rows; ++row)
			for (uint32_t column = 0; column < columns; ++column) {
				const size_t x = (size_t(column) * 2 + 1) * width / (columns * 2);
				const size_t y = (size_t(row) * 2 + 1) * height / (rows * 2);
				const std::byte *const texel = pixels.data() + (y * width + x) * stride;
				for (int channel = 0; channel < 4; ++channel) {
					const auto level = std::to_integer<size_t>(texel[single ? 0 : channel]);
					sum[channel] += single && channel == 3	 ? 1.0
									: curved && channel != 3 ? LINEAR[level]
															 : double(level) / 255.0;
				}
			}
		return glm::vec4(sum / double(columns * rows));
	}

	bool TextureTable::Adopt(
		const core::Name &name,
		SDL_GPUTexture *texture,
		uint32_t width,
		uint32_t height,
		size_t bytes,
		core::Name owner,
		assets::TextureFormat format
	) {
		if (Device == nullptr || !name.IsValid() || texture == nullptr ||
			!detail::TextureStorageFor(format)) {
			return false;
		}

		// **Refused before the swap, so a full table leaves the caller its
		// texture.** The alternative - release the old entry and then discover
		// there is no room - would drop a working picture to make space for one
		// that is not going in.
		if (UploadedBytes > MaximumBytes || bytes > MaximumBytes - UploadedBytes) {
			ENGINE_WARN("texture table: full, refusing {}", name.Text());
			return false;
		}

		Entry entry;
		entry.Texture = texture;
		entry.Bytes = bytes;
		entry.Revision = ++ContentGeneration;
		entry.Width = width;
		entry.Height = height;
		entry.Format = format;
		entry.CopyStatus = TextureCopyStatus::Unsupported;

		// No flipbook fields: a rendered picture is one frame by construction,
		// and claiming a grid would make `FlipbookCell` walk cells that are not
		// there.

		const auto existing = Textures.find(TextureKey(name, owner));
		if (existing != Textures.end()) {
			gpu::ReleaseTexture(Device, existing->second.Texture);
			UploadedBytes -= std::min(UploadedBytes, existing->second.Bytes);
			RetainedCopyBytes -= std::min(RetainedCopyBytes, existing->second.SourcePixels.size());
			existing->second = entry;
		} else {
			Textures.emplace(TextureKey(name, owner), entry);
		}

		UploadedBytes += bytes;

		// Arrived, so nothing is coming for it any more. Done here rather than
		// left to the caller because there is no path where a registered
		// texture is still in flight, and a rule the type enforces is one no
		// host can forget.
		Awaiting.erase(TextureKey(name, owner));
		TimingGeneration++;
		return true;
	}

	bool TextureTable::ReplaceAdopt(
		const core::Name &name,
		SDL_GPUTexture *texture,
		uint32_t width,
		uint32_t height,
		size_t bytes,
		core::Name owner,
		SDL_GPUTexture *&retired,
		assets::TextureFormat format
	) {
		retired = nullptr;
		if (Device == nullptr || !name.IsValid() || texture == nullptr || !detail::TextureStorageFor(format))
			return false;
		const auto existing = Textures.find(TextureKey(name, owner));
		if (existing != Textures.end() && existing->second.Texture == texture) return false;
		const size_t oldBytes = existing == Textures.end() ? 0 : existing->second.Bytes;
		const size_t resident = UploadedBytes - std::min(UploadedBytes, oldBytes);
		if (resident > MaximumBytes || bytes > MaximumBytes - resident) return false;
		Entry entry;
		entry.Texture = texture;
		entry.Bytes = bytes;
		entry.Revision = ++ContentGeneration;
		entry.Width = width;
		entry.Height = height;
		entry.Format = format;
		entry.CopyStatus = TextureCopyStatus::Unsupported;
		if (existing != Textures.end()) {
			retired = existing->second.Texture;
			RetainedCopyBytes -= std::min(RetainedCopyBytes, existing->second.SourcePixels.size());
			UploadedBytes -= std::min(UploadedBytes, existing->second.Bytes);
			existing->second = std::move(entry);
		} else {
			Textures.emplace(TextureKey(name, owner), std::move(entry));
		}
		UploadedBytes += bytes;
		Awaiting.erase(TextureKey(name, owner));
		TimingGeneration++;
		return true;
	}

	void TextureTable::Expect(const core::Name &name, core::Name owner) {
		if (!name.IsValid()) {
			return;
		}

		// **Not conditioned on the table already holding it.** Content is
		// republished, and a name asked for again while the old texture is
		// still registered is still in flight - refusing the mark here would
		// make the second fetch invisible for no gain.
		Awaiting.insert(TextureKey(name, owner));
	}

	void TextureTable::StopExpecting(const core::Name &name, core::Name owner) {
		if (name.IsValid()) {
			Awaiting.erase(TextureKey(name, owner));
		}
	}

	bool TextureTable::Expecting(const core::Name &name, core::Name owner) const {
		return name.IsValid() && Awaiting.find(TextureKey(name, owner)) != Awaiting.end();
	}

	bool TextureTable::Drop(const core::Name &name, core::Name owner) {
		if (Device == nullptr || !name.IsValid()) {
			return false;
		}

		const auto found = Textures.find(TextureKey(name, owner));
		if (found == Textures.end()) {
			return false;
		}

		gpu::ReleaseTexture(Device, found->second.Texture);
		UploadedBytes -= std::min(UploadedBytes, found->second.Bytes);
		RetainedCopyBytes -= std::min(RetainedCopyBytes, found->second.SourcePixels.size());
		Textures.erase(found);
		TimingGeneration++;
		return true;
	}
	size_t TextureTable::DropOwner(core::Name owner) {
		if (!owner.IsValid()) return 0;
		const uint32_t ownerId = owner.Id();
		if (uint32_t(Bands.Key >> 32) == ownerId) AbandonBands();
		std::erase_if(Awaiting, [ownerId](uint64_t key) { return uint32_t(key >> 32) == ownerId; });
		const size_t removed = std::erase_if(Textures, [&](const auto &pair) {
			if (uint32_t(pair.first >> 32) != ownerId) return false;
			gpu::ReleaseTexture(Device, pair.second.Texture);
			UploadedBytes -= std::min(UploadedBytes, pair.second.Bytes);
			RetainedCopyBytes -= std::min(RetainedCopyBytes, pair.second.SourcePixels.size());
			return true;
		});
		if (removed != 0) TimingGeneration++;
		return removed;
	}
}
