// Stands between a client and its own SDL and writes what the `upscale` node read and made, for chosen
// frames of a `--capture-sequence`. SDL loads it by itself from `SDL3_DYNAMIC_API`, static or not, so any
// client can be asked and none has to be built for it. `capture.py` builds it, runs it and reads the files:
//
//   N.src  the drawn picture         N.hnt, N.srf  what `temporal-hints.comp` wrote
//   N.out  the picture built up      N.ref         a large picture averaged down
//   N.txt  the two sizes, the jitter, whether there was a history, and the matrix from this frame's
//          clip space to the last one's, a column after another
//
// HOOK_DIR     where to
// HOOK_ENTRY   the address of `SDL_DYNAPI_entry` in the client, in hexadecimal
// HOOK_WIDTH   the target's width
// HOOK_INPUTS  frames to write the inputs of, as `first+count,first+count`
// HOOK_RESULTS frames to write the picture of
// HOOK_PICTURE what that picture is: `temporal`, `large` for one four times the target's size, or `other`
//              for another upscaler's
// HOOK_REST    milliseconds to leave the graphics card to others after a frame

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <immintrin.h>
#include <link.h>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {
	enum Index {
#define SDL_DYNAPI_PROC(rc, fn, params, args, ret) INDEX_##fn,
#include "SDL_dynapi_procs.h"
#undef SDL_DYNAPI_PROC
	};

	// SDL's own functions, by `Index`.
	std::vector<void *> Real;
#define REAL(fn) reinterpret_cast<decltype(&fn)>(Real[INDEX_##fn])

	struct Image {
		Uint32 Width, Height;
		SDL_GPUTextureFormat Format;
	};
	std::unordered_map<SDL_GPUTexture *, Image> Images;
	SDL_GPUDevice *Device = nullptr;

	// The compute pass being recorded.
	struct ComputePass {
		SDL_GPUCommandBuffer *Command = nullptr;
		std::vector<SDL_GPUTexture *> Writes, Reads;
		float Uniforms[36]{};
		Uint32 UniformBytes = 0;
	} Compute;
	// What `temporal-hints.comp` was given and wrote last.
	SDL_GPUTexture *Surface = nullptr;
	float Reprojection[16]{};

	// The render pass being recorded, and the picture `upscale-sharpen.frag` reads in it.
	SDL_GPUCommandBuffer *DrawCommand = nullptr;
	SDL_GPUTexture *Wanted = nullptr;

	// A picture on its way back from the device.
	struct Download {
		SDL_GPUTransferBuffer *Buffer;
		std::string Extension;
		Uint32 Width, Height, Bytes, Shrink;
	};
	std::vector<Download> Downloads;
	std::string Note;
	int Frame = 0;

	// Empty where there is none, and ends in a zero either way.
	std::string_view Setting(const char *name) {
		// arch-waiver environment-read: capture.py has no other way to reach a library that is preloaded
		const char *value = getenv(name);
		return value != nullptr ? value : "";
	}

	bool Listed(const char *name) {
		for (const char *at = Setting(name).data(); at != nullptr; at = strchr(at, ',')) {
			if (*at == ',') ++at;
			int first = 0, count = 0;
			if (sscanf(at, "%d+%d", &first, &count) == 2 && Frame >= first && Frame < first + count)
				return true;
		}
		return false;
	}

	Uint32 TargetWidth() {
		static const Uint32 width = Uint32(atoi(Setting("HOOK_WIDTH").data()));
		return width;
	}

	void Forget() {
		for (const Download &download : Downloads)
			REAL(SDL_ReleaseGPUTransferBuffer)(Device, download.Buffer);
		Downloads.clear();
	}

	void Take(
		SDL_GPUCommandBuffer *command,
		SDL_GPUTexture *texture,
		const char *extension,
		Uint32 width,
		Uint32 height,
		Uint32 shrink = 1
	) {
		const auto found = Images.find(texture);
		if (found == Images.end() || width > found->second.Width || height > found->second.Height) return;
		const Uint32 bytes = found->second.Format == SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT	? 8
							 : found->second.Format == SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT ? 16
																								: 0;
		if (bytes == 0) return;
		const SDL_GPUTransferBufferCreateInfo info{
			SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, width * height * bytes, 0
		};
		SDL_GPUTransferBuffer *const buffer = REAL(SDL_CreateGPUTransferBuffer)(Device, &info);
		SDL_GPUTextureRegion from{};
		from.texture = texture;
		from.w = width;
		from.h = height;
		from.d = 1;
		const SDL_GPUTextureTransferInfo to{buffer, 0, width, height};
		SDL_GPUCopyPass *const pass = REAL(SDL_BeginGPUCopyPass)(command);
		REAL(SDL_DownloadFromGPUTexture)(pass, &from, &to);
		REAL(SDL_EndGPUCopyPass)(pass);
		Downloads.push_back({buffer, extension, width, height, bytes, shrink});
	}

	// The means of every square of `by` pixels of a picture in halves.
	std::vector<Uint16> Averaged(const Uint16 *pixels, Uint32 width, Uint32 height, Uint32 by) {
		const Uint32 wide = width / by, high = height / by;
		std::vector<Uint16> small(size_t(wide) * high * 4);
		const auto lines = [&](Uint32 first, Uint32 end) {
			for (Uint32 y = first; y < end; ++y)
				for (Uint32 x = 0; x < wide; ++x) {
					__m128 sum = _mm_setzero_ps();
					for (Uint32 row = 0; row < by; ++row)
						for (Uint32 column = 0; column < by; ++column) {
							const Uint16 *at = pixels + 4 * (size_t(y * by + row) * width + x * by + column);
							sum = _mm_add_ps(
								sum, _mm_cvtph_ps(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(at)))
							);
						}
					_mm_storel_epi64(
						reinterpret_cast<__m128i *>(small.data() + 4 * (size_t(y) * wide + x)),
						_mm_cvtps_ph(_mm_mul_ps(sum, _mm_set1_ps(1.0f / float(by * by))), 0)
					);
				}
		};
		std::vector<std::thread> threads;
		for (Uint32 part = 0; part < 4; ++part)
			threads.emplace_back(lines, high * part / 4, high * (part + 1) / 4);
		for (std::thread &thread : threads)
			thread.join();
		return small;
	}

	void Write(const std::string &path, const void *data, size_t bytes) {
		if (FILE *const file = fopen(path.c_str(), "wb")) {
			fwrite(data, 1, bytes, file);
			fclose(file);
		}
	}

	SDL_GPUDevice *CreateDevice(SDL_PropertiesID properties) {
		return Device = REAL(SDL_CreateGPUDeviceWithProperties)(properties);
	}

	SDL_GPUTexture *CreateTexture(SDL_GPUDevice *device, const SDL_GPUTextureCreateInfo *info) {
		SDL_GPUTexture *const texture = REAL(SDL_CreateGPUTexture)(device, info);
		if (texture != nullptr) Images[texture] = {info->width, info->height, info->format};
		return texture;
	}

	SDL_GPUComputePass *BeginCompute(
		SDL_GPUCommandBuffer *command,
		const SDL_GPUStorageTextureReadWriteBinding *textures,
		Uint32 textureCount,
		const SDL_GPUStorageBufferReadWriteBinding *buffers,
		Uint32 bufferCount
	) {
		Compute = {};
		Compute.Command = command;
		for (Uint32 index = 0; index < textureCount; ++index)
			Compute.Writes.push_back(textures[index].texture);
		return REAL(SDL_BeginGPUComputePass)(command, textures, textureCount, buffers, bufferCount);
	}

	void BindCompute(
		SDL_GPUComputePass *pass, Uint32 first, const SDL_GPUTextureSamplerBinding *bindings, Uint32 count
	) {
		Compute.Reads.clear();
		for (Uint32 index = 0; index < count; ++index)
			Compute.Reads.push_back(bindings[index].texture);
		REAL(SDL_BindGPUComputeSamplers)(pass, first, bindings, count);
	}

	void PushCompute(SDL_GPUCommandBuffer *command, Uint32 slot, const void *data, Uint32 bytes) {
		if (slot == 0) {
			Compute.UniformBytes = bytes;
			memcpy(Compute.Uniforms, data, std::min<size_t>(bytes, sizeof Compute.Uniforms));
		}
		REAL(SDL_PushGPUComputeUniformData)(command, slot, data, bytes);
	}

	// Knows the two passes of the `temporal` method by what is bound to them.
	void EndCompute(SDL_GPUComputePass *pass) {
		REAL(SDL_EndGPUComputePass)(pass);
		const auto &[command, writes, reads, uniforms, bytes] = Compute;
		if (writes.size() == 2 && reads.size() == 8 && bytes == sizeof Compute.Uniforms) {
			Surface = writes[1];
			memcpy(Reprojection, uniforms, sizeof Reprojection);
		}
		if (writes.size() != 2 || reads.size() != 4 || bytes != 48 || uniforms[4] != float(TargetWidth()) ||
			std::abs(uniforms[2] * uniforms[0] - 1.0f) > 0.01f)
			return;
		const bool inputs = Listed("HOOK_INPUTS"),
				   result = Setting("HOOK_PICTURE") == "temporal" && Listed("HOOK_RESULTS");
		if (!inputs && !result) return;
		Forget();
		const auto width = Uint32(uniforms[0]), height = Uint32(uniforms[1]);
		if (result) Take(command, writes[0], "out", Uint32(uniforms[4]), Uint32(uniforms[5]));
		if (inputs) {
			Take(command, reads[0], "src", width, height);
			Take(command, reads[1], "hnt", width, height);
			Take(command, Surface, "srf", width, height);
		}
		char text[200];
		snprintf(
			text,
			sizeof text,
			"%g %g %g %g %.9g %.9g %g",
			uniforms[4],
			uniforms[5],
			uniforms[0],
			uniforms[1],
			uniforms[8],
			uniforms[9],
			uniforms[10]
		);
		Note = text;
		for (const float value : Reprojection) {
			snprintf(text, sizeof text, " %.9g", value);
			Note += text;
		}
	}

	SDL_GPURenderPass *BeginRender(
		SDL_GPUCommandBuffer *command,
		const SDL_GPUColorTargetInfo *targets,
		Uint32 count,
		const SDL_GPUDepthStencilTargetInfo *depth
	) {
		DrawCommand = command;
		Wanted = nullptr;
		return REAL(SDL_BeginGPURenderPass)(command, targets, count, depth);
	}

	// The sharpening reads the picture through one sampler and the drawn scene through another.
	void BindFragment(
		SDL_GPURenderPass *pass, Uint32 first, const SDL_GPUTextureSamplerBinding *bindings, Uint32 count
	) {
		if (first == 0 && count == 2 && bindings[0].sampler != bindings[1].sampler) {
			Wanted = bindings[Setting("HOOK_PICTURE") == "large" ? 1 : 0].texture;
		}
		REAL(SDL_BindGPUFragmentSamplers)(pass, first, bindings, count);
	}

	void EndRender(SDL_GPURenderPass *pass) {
		REAL(SDL_EndGPURenderPass)(pass);
		const auto found = Images.find(Wanted);
		if (Wanted == nullptr || found == Images.end() || !Listed("HOOK_RESULTS")) return;
		const auto &[width, height, format] = found->second;
		const bool large = Setting("HOOK_PICTURE") == "large" && width == 4 * TargetWidth();
		const bool other = Setting("HOOK_PICTURE") == "other" && width == TargetWidth();
		if (!large && !other) return;
		Forget();
		Note.clear();
		Take(DrawCommand, Wanted, large ? "ref" : "out", width, height, large ? 4 : 1);
	}

	// The end of a frame, by the client's own capture, whose picture is not wanted.
	bool SaveBmp(SDL_Surface *, const char *file) {
		if (!Downloads.empty()) {
			REAL(SDL_WaitForGPUIdle)(Device);
			std::string stem(file);
			stem = stem.substr(stem.rfind('/') + 1);
			stem = std::string(Setting("HOOK_DIR")) + "/" + stem.substr(0, stem.rfind('.')) + ".";
			for (const Download &from : Downloads) {
				const void *pixels = REAL(SDL_MapGPUTransferBuffer)(Device, from.Buffer, false);
				if (from.Shrink > 1) {
					const auto small =
						Averaged(static_cast<const Uint16 *>(pixels), from.Width, from.Height, from.Shrink);
					Write(stem + from.Extension, small.data(), small.size() * sizeof(Uint16));
				} else {
					Write(stem + from.Extension, pixels, size_t(from.Width) * from.Height * from.Bytes);
				}
				REAL(SDL_UnmapGPUTransferBuffer)(Device, from.Buffer);
			}
			if (!Note.empty()) Write(stem + "txt", Note.data(), Note.size());
			Forget();
		}
		++Frame;
		if (const int rest = atoi(Setting("HOOK_REST").data()); rest > 0) REAL(SDL_Delay)(Uint32(rest));
		return true;
	}
}

extern "C" __attribute__((visibility("default"))) Sint32
SDL_DYNAPI_entry(Uint32 version, void *functions, Uint32 bytes) {
	uintptr_t base = 0;
	dl_iterate_phdr(
		[](dl_phdr_info *info, size_t, void *found) {
			*static_cast<uintptr_t *>(found) = info->dlpi_addr;
			return 1;
		},
		&base
	);
	const auto own = reinterpret_cast<Sint32 (*)(Uint32, void *, Uint32)>(
		base + strtoull(Setting("HOOK_ENTRY").data(), nullptr, 16)
	);
	if (own(version, functions, bytes) < 0) return -1;
	void **const table = static_cast<void **>(functions);
	Real.assign(table, table + bytes / sizeof(void *));
#define PUT(fn, mine) table[INDEX_##fn] = reinterpret_cast<void *>(static_cast<decltype(&fn)>(&mine))
	PUT(SDL_CreateGPUDeviceWithProperties, CreateDevice);
	PUT(SDL_CreateGPUTexture, CreateTexture);
	PUT(SDL_BeginGPUComputePass, BeginCompute);
	PUT(SDL_BindGPUComputeSamplers, BindCompute);
	PUT(SDL_PushGPUComputeUniformData, PushCompute);
	PUT(SDL_EndGPUComputePass, EndCompute);
	PUT(SDL_BeginGPURenderPass, BeginRender);
	PUT(SDL_BindGPUFragmentSamplers, BindFragment);
	PUT(SDL_EndGPURenderPass, EndRender);
	PUT(SDL_SaveBMP, SaveBmp);
	return 0;
}
