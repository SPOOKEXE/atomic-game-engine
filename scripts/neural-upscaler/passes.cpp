// Runs the network's shaders by themselves on an SDL device. `passes.py` builds and calls it.
//
//   passes once SHADERS LAYERS FOLDER WIDTH HEIGHT JITTER_X JITTER_Y
//       reads src, hnt, srf, last, stateA, stateB, stateC and eye of FOLDER and writes picture there
//   passes time SHADERS LAYERS WIDTH HEIGHT
//       prints what a frame costs the device, from fences around many of them
//
// WIDTH and HEIGHT are the target's.

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {
	SDL_GPUDevice *Device = nullptr;

	[[noreturn]] void Fail(const std::string &what) {
		fprintf(stderr, "%s: %s\n", what.c_str(), SDL_GetError());
		exit(1);
	}

	std::vector<char> Read(const std::string &path) {
		std::ifstream file(path, std::ios::binary);
		if (!file) Fail(path);
		return {std::istreambuf_iterator<char>(file), {}};
	}

	SDL_GPUComputePipeline *Load(const std::string &path, uint32_t reads, uint32_t writes) {
		const std::vector<char> code = Read(path);
		SDL_GPUComputePipelineCreateInfo info{};
		info.code = reinterpret_cast<const Uint8 *>(code.data());
		info.code_size = code.size();
		info.entrypoint = "main";
		info.format = SDL_GPU_SHADERFORMAT_SPIRV;
		info.num_samplers = reads;
		info.num_readwrite_storage_textures = writes;
		info.num_uniform_buffers = 1;
		info.threadcount_x = info.threadcount_y = 8;
		info.threadcount_z = 1;
		SDL_GPUComputePipeline *const pipeline = SDL_CreateGPUComputePipeline(Device, &info);
		if (pipeline == nullptr) Fail(path);
		return pipeline;
	}

	struct Image {
		SDL_GPUTexture *Texture = nullptr;
		uint32_t Width = 0, Height = 0, Bytes = 8;
	};

	Image Make(uint32_t width, uint32_t height, bool single = false) {
		SDL_GPUTextureCreateInfo info{};
		info.format =
			single ? SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT : SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
		info.width = width;
		info.height = height;
		info.layer_count_or_depth = info.num_levels = 1;
		SDL_GPUTexture *const texture = SDL_CreateGPUTexture(Device, &info);
		if (texture == nullptr) Fail("texture");
		return {texture, width, height, single ? 16u : 8u};
	}

	// Copies a whole image to the device, or from it.
	void Move(const Image &image, std::vector<char> &data, bool up) {
		const uint32_t bytes = image.Width * image.Height * image.Bytes;
		const SDL_GPUTransferBufferCreateInfo info{
			up ? SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD : SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, bytes, 0
		};
		SDL_GPUTransferBuffer *const buffer = SDL_CreateGPUTransferBuffer(Device, &info);
		if (up) {
			if (data.size() != bytes) Fail("an input has another size");
			memcpy(SDL_MapGPUTransferBuffer(Device, buffer, false), data.data(), bytes);
			SDL_UnmapGPUTransferBuffer(Device, buffer);
		}
		SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(Device);
		SDL_GPUCopyPass *const pass = SDL_BeginGPUCopyPass(command);
		const SDL_GPUTextureTransferInfo memory{buffer, 0, image.Width, image.Height};
		SDL_GPUTextureRegion region{};
		region.texture = image.Texture;
		region.w = image.Width;
		region.h = image.Height;
		region.d = 1;
		if (up) {
			// arch-waiver gpu-transfer: no engine runs here whose traffic table could count it
			SDL_UploadToGPUTexture(pass, &memory, &region, false);
		} else {
			// arch-waiver gpu-transfer: no engine runs here whose traffic table could count it
			SDL_DownloadFromGPUTexture(pass, &region, &memory);
		}
		SDL_EndGPUCopyPass(pass);
		SDL_SubmitGPUCommandBuffer(command);
		SDL_WaitForGPUIdle(Device);
		if (!up) {
			data.resize(bytes);
			memcpy(data.data(), SDL_MapGPUTransferBuffer(Device, buffer, false), bytes);
		}
		SDL_ReleaseGPUTransferBuffer(Device, buffer);
	}
}

int main(int count, char **words) {
	if (count < 6) return 2;
	const bool once = std::string(words[1]) == "once";
	const std::string shaders = std::string(words[2]) + "/", folder = once ? std::string(words[4]) + "/" : "";
	const auto layers = uint32_t(atoi(words[3]));
	char **const sizes = words + (once ? 5 : 4);
	const uint32_t width = uint32_t(atoi(sizes[0])) / 2, height = uint32_t(atoi(sizes[1])) / 2;
	if (!SDL_Init(SDL_INIT_VIDEO)) Fail("SDL");
	Device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, false, "vulkan");
	if (Device == nullptr) Fail("device");
	SDL_GPUSamplerCreateInfo linear{};
	linear.min_filter = linear.mag_filter = SDL_GPU_FILTER_LINEAR;
	linear.address_mode_u = linear.address_mode_v = linear.address_mode_w =
		SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
	SDL_GPUSampler *const sampler = SDL_CreateGPUSampler(Device, &linear);

	const std::array pipelines{
		Load(shaders + "neural-gather.spv", 7, 8),
		Load(shaders + "neural-first.spv", 6, layers),
		Load(shaders + "neural-middle.spv", layers, layers),
		Load(shaders + "neural-resolve.spv", 4 + layers, 4),
	};
	const Image source = Make(width, height), hints = Make(width, height),
				surface = Make(width, height, true);
	const std::array pictures{Make(2 * width, 2 * height), Make(2 * width, 2 * height)};
	std::array<std::vector<Image>, 2> states;
	for (std::vector<Image> &state : states)
		for (int image = 0; image < 3; ++image)
			state.push_back(Make(width, height));
	// The history, what the network reads beside it, and the box of the colours lately.
	std::vector<Image> gathered{Make(2 * width, 2 * height)}, first, middle;
	for (int image = 0; image < 7; ++image)
		gathered.push_back(Make(width, height));
	for (uint32_t layer = 0; layer < layers; ++layer) {
		first.push_back(Make(width, height));
		middle.push_back(Make(width, height));
	}
	const std::vector<Image> seen(gathered.begin(), gathered.begin() + 6);
	std::vector<Image> answers{gathered[0], gathered[1], gathered[6], gathered[7]};
	answers.insert(answers.end(), middle.begin(), middle.end());

	struct {
		int Drawn[4];
		float Jitter[4];
		// The matrix from this frame's clip space to the last one's, and the height of a drawn pixel a
		// metre away.
		float Eye[20];
	} uniforms{
		{int(width), int(height), 0, 0},
		{0.1f, -0.2f, 1.0f, 0.0f},
		{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0.01f}
	};
	const std::array inputs{source, hints, surface, pictures[0], states[0][0], states[0][1], states[0][2]};
	if (once) {
		uniforms.Jitter[0] = float(atof(words[7]));
		uniforms.Jitter[1] = float(atof(words[8]));
		const std::array names{"src", "hnt", "srf", "last", "stateA", "stateB", "stateC"};
		for (size_t index = 0; index < names.size(); ++index) {
			std::vector<char> data = Read(folder + names[index]);
			Move(inputs[index], data, true);
		}
		const std::vector<char> eye = Read(folder + "eye");
		memcpy(uniforms.Eye, eye.data(), std::min(eye.size(), sizeof uniforms.Eye));
	} else {
		// Halves between an eighth and a half, and no motion.
		srand(1);
		for (const Image &image : {source, pictures[0], pictures[1]}) {
			std::vector<char> data(size_t(image.Width) * image.Height * image.Bytes);
			for (size_t at = 0; at < data.size(); at += 2) {
				const auto half = Uint16(0x3000 + rand() % 0x800);
				memcpy(data.data() + at, &half, 2);
			}
			Move(image, data, true);
		}
	}

	const auto run = [&](SDL_GPUCommandBuffer *command,
						 size_t which,
						 const std::vector<Image> &reads,
						 const std::vector<Image> &writes) {
		std::vector<SDL_GPUStorageTextureReadWriteBinding> targets;
		for (const Image &image : writes)
			targets.push_back({image.Texture, 0, 0, true, 0, 0, 0});
		std::vector<SDL_GPUTextureSamplerBinding> sampled;
		for (const Image &image : reads)
			sampled.push_back({image.Texture, sampler});
		SDL_GPUComputePass *const pass =
			SDL_BeginGPUComputePass(command, targets.data(), uint32_t(targets.size()), nullptr, 0);
		SDL_BindGPUComputePipeline(pass, pipelines[which]);
		SDL_BindGPUComputeSamplers(pass, 0, sampled.data(), uint32_t(sampled.size()));
		SDL_DispatchGPUCompute(pass, (width + 7) / 8, (height + 7) / 8, 1);
		SDL_EndGPUComputePass(pass);
	};
	// `only` is one of the passes, or all of them.
	const auto frame = [&](SDL_GPUCommandBuffer *command, size_t now, int only) {
		const size_t before = 1 - now;
		SDL_PushGPUComputeUniformData(command, 0, &uniforms, sizeof uniforms);
		if (only < 0 || only == 0)
			run(command,
				0,
				{source,
				 hints,
				 surface,
				 pictures[before],
				 states[before][0],
				 states[before][1],
				 states[before][2]},
				gathered);
		if (only < 0 || only == 1) run(command, 1, seen, first);
		if (only < 0 || only == 2) run(command, 2, first, middle);
		if (only < 0 || only == 3)
			run(command, 3, answers, {pictures[now], states[now][0], states[now][1], states[now][2]});
	};

	if (once) {
		SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(Device);
		frame(command, 1, -1);
		SDL_SubmitGPUCommandBuffer(command);
		SDL_WaitForGPUIdle(Device);
		std::vector<char> data;
		Move(pictures[1], data, false);
		std::ofstream(folder + "picture", std::ios::binary).write(data.data(), std::streamsize(data.size()));
		return 0;
	}

	const auto milliseconds = [&](int only, int frames) {
		SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(Device);
		for (int index = 0; index < frames; ++index)
			frame(command, size_t(index & 1), only);
		SDL_GPUFence *const fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
		const Uint64 began = SDL_GetTicksNS();
		SDL_WaitForGPUFences(Device, true, &fence, 1);
		const double took = double(SDL_GetTicksNS() - began) / 1e6;
		SDL_ReleaseGPUFence(Device, fence);
		return took;
	};
	// A card that has been idle runs slowly at first.
	for (int warm = 0; warm < 30; ++warm)
		milliseconds(-1, 6);
	const std::array names{"all four", "gather", "first", "middle", "resolve"};
	for (int only = -1; only < 4; ++only) {
		// The difference of a long run and a short one leaves the cost of asking out.
		std::vector<double> costs;
		for (int round = 0; round < 40; ++round) {
			const double few = milliseconds(only, 2), many = milliseconds(only, 10);
			costs.push_back((many - few) / 8);
			SDL_Delay(4);
		}
		std::ranges::sort(costs);
		printf(
			"%ux%u %-8s median %.3f ms, least %.3f ms\n",
			2 * width,
			2 * height,
			names[size_t(only + 1)],
			costs[costs.size() / 2],
			costs.front()
		);
	}
	return 0;
}
