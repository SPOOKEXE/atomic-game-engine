#include "resources/DeviceShaders.hpp"

#include "WgslTranslate.hpp"

#include <engine/core/Paths.hpp>
#include <engine/core/Profiling.hpp>

#include <cstdint>
#include <emscripten/em_js.h>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The translator is a module of its own, `mono.browserclient/wgsl`. Every thread that translates
// has one, because a module without shared memory belongs to a thread.
//
// Translates and answers how long the text is, below zero when it is an error's.
// clang-format off
EM_JS(int, atomic_wgsl_translate, (const uint8_t *program, size_t programSize, const uint32_t *words, size_t size), {
	const encode = (text) => ({ good: false, text: new TextEncoder().encode(text) });
	let answer;
	try {
		const wgsl = globalThis.atomicWgsl ??=
			new WebAssembly.Instance(new WebAssembly.Module(HEAPU8.slice(program, program + programSize)), {}).exports;
		const given = wgsl.wgsl_alloc(size);
		new Uint8Array(wgsl.memory.buffer).set(HEAPU8.subarray(words, words + size), given);
		const block = wgsl.wgsl_translate(given, size);
		wgsl.wgsl_free(given, size);
		const head = new DataView(wgsl.memory.buffer, block, 8);
		const good = head.getUint32(0, true) === 1, length = head.getUint32(4, true);
		answer = { good, text: new Uint8Array(wgsl.memory.buffer, block + 8, length).slice() };
		wgsl.wgsl_free(block, length + 8);
	} catch (error) {
		// It stopped halfway, so what it holds cannot be trusted.
		globalThis.atomicWgsl = undefined;
		answer = encode(String(error));
	}
	globalThis.atomicWgslAnswer = answer.text;
	return answer.good ? answer.text.length : -answer.text.length;
});

EM_JS(void, atomic_wgsl_take, (char *text), {
	HEAPU8.set(globalThis.atomicWgslAnswer, text);
	globalThis.atomicWgslAnswer = undefined;
});
// clang-format on

namespace engine::render {
	namespace {
		// Names the backend keeps in its own source file, not in a header.
		constexpr const char *SMALL_UPLOAD = "SDL.internal.gpu.device.create.webgpu.pseudomapsizethreshold";
		constexpr const char *BIND_GROUP_AGE = "SDL.internal.gpu.device.create.webgpu.bindgroupexpiry";

		// WGSL refuses a sample with derivatives in a branch that not every pixel takes. Vulkan
		// leaves its gradient undefined, which these shaders are written to live with.
		constexpr std::string_view LIKE_VULKAN = "diagnostic(off, derivative_uniformity);\n";

		const std::vector<uint8_t> &Translator() {
			static const std::vector<uint8_t> program = [] {
				std::ifstream file(core::Paths::Assets() / "wgsl.wasm", std::ios::binary);
				return std::vector<uint8_t>(std::istreambuf_iterator<char>(file), {});
			}();
			return program;
		}

		// The WGSL of SPIR-V bytes, or nothing with the reason left for `SDL_GetError`.
		std::optional<std::string>
		TextOf(const Uint8 *code, size_t size, ShaderStage stage, uint32_t samplers) {
			ENGINE_PROFILE_CAT("shader to WGSL", core::ProfileCategory::Assets);
			if (Translator().empty()) {
				SDL_SetError("the page has no wgsl.wasm");
				return std::nullopt;
			}
			std::string error;
			const std::vector<uint32_t> words = PrepareForWgsl(
				{reinterpret_cast<const uint32_t *>(code), size / sizeof(uint32_t)}, stage, samplers, error
			);
			if (words.empty()) {
				SDL_SetError("%s", error.c_str());
				return std::nullopt;
			}
			const int length = atomic_wgsl_translate(
				Translator().data(), Translator().size(), words.data(), words.size() * sizeof(uint32_t)
			);
			std::string text(size_t(length < 0 ? -length : length), '\0');
			atomic_wgsl_take(text.data());
			if (length > 0) return std::string(LIKE_VULKAN) + text;
			SDL_SetError("cannot be translated to WGSL: %s", text.c_str());
			return std::nullopt;
		}
	}

	void AdaptDevice(SDL_PropertiesID properties) {
		SDL_SetStringProperty(properties, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, "webgpu");
		SDL_SetBooleanProperty(properties, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, false);
		SDL_SetBooleanProperty(properties, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_WGSL_BOOLEAN, true);
		SDL_ClearProperty(properties, SDL_PROP_GPU_DEVICE_CREATE_VULKAN_OPTIONS_POINTER);
		// Written straight through the queue at any size. The other way maps, and waits for that.
		SDL_SetNumberProperty(properties, SMALL_UPLOAD, std::numeric_limits<int32_t>::max());
		// A resized view leaves its old bind groups behind, and each holds textures.
		SDL_SetNumberProperty(properties, BIND_GROUP_AGE, 600);
	}

	SDL_GPUShader *CreateDeviceShader(SDL_GPUDevice *device, const SDL_GPUShaderCreateInfo &info) {
		const ShaderStage stage =
			info.stage == SDL_GPU_SHADERSTAGE_VERTEX ? ShaderStage::Vertex : ShaderStage::Fragment;
		const auto text = TextOf(info.code, info.code_size, stage, info.num_samplers);
		if (!text) return nullptr;
		SDL_GPUShaderCreateInfo adapted = info;
		adapted.code = reinterpret_cast<const Uint8 *>(text->data());
		adapted.code_size = text->size();
		adapted.format = SDL_GPU_SHADERFORMAT_WGSL;
		return SDL_CreateGPUShader(device, &adapted);
	}

	SDL_GPUComputePipeline *
	CreateDeviceCompute(SDL_GPUDevice *device, const SDL_GPUComputePipelineCreateInfo &info) {
		const auto text = TextOf(info.code, info.code_size, ShaderStage::Compute, info.num_samplers);
		if (!text) return nullptr;
		SDL_GPUComputePipelineCreateInfo adapted = info;
		adapted.code = reinterpret_cast<const Uint8 *>(text->data());
		adapted.code_size = text->size();
		adapted.format = SDL_GPU_SHADERFORMAT_WGSL;
		return SDL_CreateGPUComputePipeline(device, &adapted);
	}
}
