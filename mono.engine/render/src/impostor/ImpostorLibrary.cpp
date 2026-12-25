#include "impostor/ImpostorLibrary.hpp"

#include "RendererState.hpp"
#include "SceneDepth.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "presentation/GpuCommandIdentity.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/matrix.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>

namespace engine::render {
	namespace {
		// What an impostor has to reach to be shown.
		constexpr float IMPOSTOR_LEAST_OUTLINE = 0.85f, IMPOSTOR_MOST_COLOUR = 0.05f;
		// The same for its worst view. Thin bars that line up from one side and not
		// from the next fail here: a lattice tower's worst is 0.69 and a bare tree's
		// too, where crowns reach 0.84 and solids 0.92.
		constexpr float IMPOSTOR_LEAST_VIEW = 0.78f;
		// The shortest side of the squeezed box over the longest. A flatter mesh
		// would have its angles bent too far.
		constexpr float IMPOSTOR_FLATTEST = 1.0f / 8.0f;
		// What an impostor has to stay under to cast its mesh's shade.
		constexpr float IMPOSTOR_MOST_SHADE = 0.15f, IMPOSTOR_MOST_VIEW_SHADE = 0.3f;
		// How far from its mesh's area an impostor may cover without a coarser mesh that is
		// further off.
		constexpr float IMPOSTOR_MOST_COVER = 0.1f;
		// Frames after a bake before another recipe may start one, because the
		// textures of a new place arrive a mip at a time.
		constexpr uint64_t IMPOSTOR_REST_FRAMES = 120;
		// Frames a half baked mesh waits for something to want it again.
		constexpr uint64_t IMPOSTOR_WAIT_FRAMES = 30;
		// Frames the working images outlive the last bake, and an atlas for shade alone
		// the last map that drew it.
		constexpr uint64_t IMPOSTOR_WORK_FRAMES = 240;
		constexpr uint32_t IMPOSTOR_SIDE = IMPOSTOR_VIEWS * IMPOSTOR_TILE;
		constexpr uint32_t IMPOSTOR_SHRINKS = std::bit_width(IMPOSTOR_SAMPLES);
		// Frames an atlas is worth what it saved at best, so a look aside costs it nothing.
		constexpr uint64_t IMPOSTOR_WORTH_FRAMES = 600;
		// From here on a pixel of a check counts as covered: half of its 16 samples. Drivers
		// store that half as 127 or as 128, so the limit lies between it and 7 samples.
		constexpr uint8_t IMPOSTOR_COVERED = 120;
		// `IMPOSTOR_GAIN` of `impostor-common.glsl`.
		constexpr float IMPOSTOR_GAIN = 2.0f;

		constexpr SDL_GPUTextureUsageFlags IMPOSTOR_DRAWN =
			SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;

		// `Check` of `impostor-check.vert`.
		struct ImpostorCheckUniforms {
			glm::vec4 Columns{float(IMPOSTOR_VIEWS), 0.0f, 0.0f, 0.0f};
			std::array<glm::vec4, IMPOSTOR_VIEWS> Eyes{};
		};

		uint64_t ImpostorBytes(uint32_t width, uint32_t height, uint32_t levels) {
			uint64_t bytes = 0;
			for (uint32_t level = 0; level < levels; ++level)
				bytes += uint64_t(std::max(width >> level, 1u)) * std::max(height >> level, 1u) * 4;
			return bytes;
		}

		SDL_GPUTexture *ImpostorImage(
			SDL_GPUDevice *device,
			SDL_GPUTextureFormat format,
			SDL_GPUTextureUsageFlags usage,
			uint32_t width,
			uint32_t height,
			uint32_t levels
		) {
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D;
			info.format = format;
			info.usage = usage;
			info.width = width;
			info.height = height;
			info.layer_count_or_depth = 1;
			info.num_levels = levels;
			return gpu::CreateTexture(device, &info);
		}

		void DropImage(SDL_GPUDevice *device, SDL_GPUTexture *&image) {
			if (image != nullptr) gpu::ReleaseTexture(device, std::exchange(image, nullptr));
		}

		// Directions between the baked ones, spread over the whole sphere: each is
		// near the middle of the three views that are mixed for it, which is where
		// an impostor is at its worst.
		std::array<ImpostorAxes, IMPOSTOR_VIEWS> ImpostorProbes() {
			std::array<ImpostorAxes, IMPOSTOR_VIEWS> probes;
			for (uint32_t probe = 0; probe < probes.size(); ++probe) {
				const uint32_t column = probe % 4, row = probe / 4;
				const glm::vec2 tile(column * 4 + 1 + row % 2, row * 4 + 1 + probe % 3);
				probes[probe] =
					ImpostorAxesAt(tile + glm::vec2(1.0f + float(probe % 2), 2.0f - float(probe % 2)) / 3.0f);
			}
			return probes;
		}

		float ImpostorLinear(uint8_t stored) {
			const float value = float(stored) / 255.0f;
			return value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
		}
		float ImpostorShown(float linear) {
			linear = std::clamp(linear, 0.0f, 1.0f);
			return linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
		}
	}

	// --- Shapes and measures --------------------------------------------------

	glm::vec4 ImpostorEye(const glm::mat4 &viewProjection) {
		// The point whose clip place is nowhere but in depth, which is what the
		// three rows without depth have in common.
		const glm::dmat4 rows = glm::transpose(glm::dmat4(viewProjection));
		const glm::dvec3 x(rows[0]), y(rows[1]), w(rows[3]);
		const glm::dvec3 at =
			-(rows[0].w * glm::cross(y, w) + rows[1].w * glm::cross(w, x) + rows[3].w * glm::cross(x, y));
		const double flat = glm::dot(x, glm::cross(y, w));
		const double length = glm::length(at);
		if (std::abs(flat) > length * 1e-9) return glm::vec4(at / flat, 1.0);
		const glm::dvec3 way = at / std::max(length, 1e-300);
		return glm::vec4(glm::dot(way, glm::dvec3(rows[2])) > 0.0 ? -way : way, 0.0);
	}

	ImpostorAxes ImpostorAxesAt(glm::vec2 place) {
		glm::vec2 square = place / float(IMPOSTOR_VIEWS - 1) * 2.0f - 1.0f;
		const float height = 1.0f - std::abs(square.x) - std::abs(square.y);
		// The corners fold under to the nadir.
		if (height < 0.0f)
			square = {
				(1.0f - std::abs(square.y)) * (square.x < 0.0f ? -1.0f : 1.0f),
				(1.0f - std::abs(square.x)) * (square.y < 0.0f ? -1.0f : 1.0f)
			};
		ImpostorAxes axes;
		axes.Direction = glm::normalize(glm::vec3(square.x, height, square.y));
		const glm::vec3 pole =
			std::abs(axes.Direction.y) > 0.999f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
		axes.Right = glm::normalize(glm::cross(pole, axes.Direction));
		axes.Up = glm::cross(axes.Direction, axes.Right);
		return axes;
	}

	bool ImpostorBoxReader::Read(const MeshTable &meshes, const MeshEntry &mesh, size_t most) {
		if (Next == 0) {
			Box.Centre = {mesh.Centre.X, mesh.Centre.Y, mesh.Centre.Z};
			Box.Half = {mesh.Extent.X, mesh.Extent.Y, mesh.Extent.Z};
			const float longest = std::max({Box.Half.x, Box.Half.y, Box.Half.z, 1e-4f});
			Box.Half = glm::max(Box.Half, glm::vec3(longest * IMPOSTOR_FLATTEST));
			Furthest = 0.0f;
		}
		const std::span<const assets::MeshVertex> vertices = meshes.HostVerticesOf(mesh);
		const size_t end = vertices.size() - Next > most ? Next + most : vertices.size();
		for (; Next < end; ++Next) {
			const auto &at = vertices[Next].Position;
			const glm::vec3 from = (glm::vec3(at[0], at[1], at[2]) - Box.Centre) / Box.Half;
			Furthest = std::max(Furthest, glm::dot(from, from));
		}
		if (Next < vertices.size()) return false;
		// A packed mesh keeps no vertices here, so its box's corner stands in.
		Box.Half *= Furthest > 0.0f ? std::sqrt(Furthest) : std::sqrt(3.0f);
		Next = 0;
		return true;
	}

	glm::mat4 ImpostorClip(const ImpostorBox &box, const ImpostorAxes &axes) {
		glm::mat4 view(1.0f);
		for (int column = 0; column < 3; ++column)
			view[column] = {axes.Right[column], axes.Up[column], -0.5f * axes.Direction[column], 0.0f};
		view[3] = {0.0f, 0.0f, 0.5f, 1.0f};
		return glm::translate(glm::scale(view, 1.0f / box.Half), -box.Centre);
	}

	ImpostorMatch CompareImpostor(
		std::span<const uint8_t> mesh, std::span<const uint8_t> impostor, uint32_t width, uint32_t height
	) {
		constexpr uint32_t BLOCK = 4;
		size_t shared = 0, joined = 0, covered = 0, misplaced = 0;
		// What is between the leaves of a pixel counts here, which the outlines leave out.
		std::array<uint64_t, 2> area{};
		double difference = 0.0;
		float worst = 1.0f, worstShade = 0.0f;
		const std::array<std::span<const uint8_t>, 2> pictures{mesh, impostor};
		for (uint32_t view = 0; view + height <= width; view += height) {
			size_t sharedHere = 0, joinedHere = 0, coveredHere = 0, misplacedHere = 0;
			for (uint32_t block = 0; block < (height / BLOCK) * (height / BLOCK); ++block) {
				const uint32_t left = view + block % (height / BLOCK) * BLOCK;
				const uint32_t top = block / (height / BLOCK) * BLOCK;
				std::array<glm::vec3, 2> sum{};
				size_t solid = 0, drawn = 0;
				for (uint32_t pixel = 0; pixel < BLOCK * BLOCK; ++pixel) {
					const size_t at = (size_t(top + pixel / BLOCK) * width + left + pixel % BLOCK) * 4;
					const bool there = mesh[at + 3] >= IMPOSTOR_COVERED,
							   shown = impostor[at + 3] >= IMPOSTOR_COVERED;
					area[0] += mesh[at + 3], area[1] += impostor[at + 3];
					joinedHere += there || shown ? 1 : 0;
					solid += there ? 1 : 0, drawn += shown ? 1 : 0;
					if (!there || !shown) continue;
					++sharedHere;
					for (size_t side = 0; side < 2; ++side) {
						const uint8_t *const stored = &pictures[side][at];
						const float share = IMPOSTOR_GAIN * 255.0f / float(stored[3]);
						for (int channel = 0; channel < 3; ++channel)
							sum[side][channel] += ImpostorShown(ImpostorLinear(stored[channel]) * share);
					}
				}
				coveredHere += solid;
				misplacedHere += solid > drawn ? solid - drawn : drawn - solid;
				const glm::vec3 apart = glm::abs(sum[0] - sum[1]);
				difference += (apart.x + apart.y + apart.z) / 3.0f;
			}
			if (joinedHere == 0) continue;
			worst = std::min(worst, float(double(sharedHere) / double(joinedHere)));
			worstShade =
				std::max(worstShade, float(double(misplacedHere) / double(std::max<size_t>(coveredHere, 1))));
			shared += sharedHere;
			joined += joinedHere;
			covered += coveredHere;
			misplaced += misplacedHere;
		}
		if (shared == 0) return {};
		return {
			float(double(shared) / double(joined)),
			worst,
			float(difference / double(shared)),
			float(double(misplaced) / double(covered)),
			worstShade,
			float(double(area[1]) / double(area[0]))
		};
	}

	bool AcceptsImpostor(const ImpostorMatch &match) {
		return match.Outline >= IMPOSTOR_LEAST_OUTLINE && match.Worst >= IMPOSTOR_LEAST_VIEW &&
			   match.Colour <= IMPOSTOR_MOST_COLOUR;
	}

	bool ReplacesMesh(const ImpostorMatch &impostor, const ImpostorMatch &coarse) {
		const float solid = std::max(std::abs(coarse.Cover - 1.0f), IMPOSTOR_MOST_COVER);
		return coarse.Outline > 0.0f && std::abs(impostor.Cover - 1.0f) <= solid &&
			   impostor.Outline >= coarse.Outline && impostor.Worst >= coarse.Worst &&
			   impostor.Shade <= coarse.Shade &&
			   impostor.Colour <= std::max(coarse.Colour, IMPOSTOR_MOST_COLOUR);
	}

	bool AcceptsImpostorShade(const ImpostorMatch &match) {
		return match.Shade <= IMPOSTOR_MOST_SHADE && match.WorstShade <= IMPOSTOR_MOST_VIEW_SHADE;
	}

	uint32_t ImpostorViewsAFrame(uint64_t triangles, uint32_t left) {
		const uint64_t fit = IMPOSTOR_FRAME_TRIANGLES / std::max<uint64_t>(triangles, 1);
		return std::min(uint32_t(std::clamp<uint64_t>(fit, 1, IMPOSTOR_VIEWS)), left);
	}

	void ImpostorColumn(SDL_GPURenderPass *pass, uint32_t column) {
		constexpr uint32_t WIDE = IMPOSTOR_TILE * IMPOSTOR_SAMPLES;
		const SDL_GPUViewport viewport{float(column * WIDE), 0.0f, float(WIDE), float(WIDE), 0.0f, 1.0f};
		const SDL_Rect scissor{int(column * WIDE), 0, int(WIDE), int(WIDE)};
		SDL_SetGPUViewport(pass, &viewport);
		SDL_SetGPUScissor(pass, &scissor);
	}

	// --- What is asked for ----------------------------------------------------

	void ImpostorLibrary::Begin(SDL_GPUDevice *device, uint64_t frame) {
		Frame = frame;
		Wanted.clear();
		Stuck = false;
		for (auto &[key, entry] : Entries) {
			if (entry.Shaded + IMPOSTOR_WORK_FRAMES < Frame) entry.Shades = false;
			if ((entry.State == Stage::Refused && !entry.Shades) || entry.Yields)
				DropAtlas(device, entry.Atlas);
		}
		std::erase_if(Entries, [](const auto &held) { return held.second.Yields; });
	}

	const ImpostorAtlas *ImpostorLibrary::Find(uint64_t key, const MeshEntry &mesh) {
		const auto found = Entries.find(key);
		if (found == Entries.end()) return nullptr;
		Entry &entry = found->second;
		entry.Used = Frame;
		return entry.Shown && entry.Mesh == mesh.Revision ? &entry.Atlas : nullptr;
	}

	const ImpostorAtlas *ImpostorLibrary::FindShade(uint64_t key, const MeshEntry &mesh) {
		const auto found = Entries.find(key);
		if (found == Entries.end()) return nullptr;
		const Entry &entry = found->second;
		return entry.Shades && entry.Mesh == mesh.Revision ? &entry.Atlas : nullptr;
	}

	void ImpostorLibrary::KeepShade(uint64_t key) {
		if (const auto found = Entries.find(key); found != Entries.end()) found->second.Shaded = Frame;
	}

	void ImpostorLibrary::Want(ImpostorSubject subject) {
		if (const auto found = Entries.find(subject.Key); found != Entries.end()) {
			Entry &entry = found->second;
			if (subject.Worth >= entry.Worth || entry.WorthAt + IMPOSTOR_WORTH_FRAMES < Frame) {
				entry.Worth = subject.Worth;
				entry.WorthAt = Frame;
			}
			const bool same = entry.Recipe == subject.Recipe && entry.Mesh == subject.Mesh->Revision;
			const bool settled = entry.State == Stage::Accepted || entry.State == Stage::Refused;
			// Shade that was not needed, or that gave its place away, is baked again once
			// a map draws it.
			const bool shade = same && entry.State == Stage::Refused && entry.Atlas.Colour == nullptr &&
							   entry.Shaded == Frame && AcceptsImpostorShade(entry.Match);
			if (settled && !shade && (same || Frame < entry.Settled + IMPOSTOR_REST_FRAMES)) return;
		}
		Wanted.push_back(std::move(subject));
	}

	bool ImpostorLibrary::Pending() const {
		// `Step` also gives the working images back once they have rested.
		return !Wanted.empty() || Fence != nullptr || Making != 0 || RowDepth != nullptr;
	}

	uint64_t ImpostorLibrary::WorkSignature() const {
		return Making != 0 || Fence != nullptr || (!Wanted.empty() && !Stuck) ? Frame | 1 : 0;
	}

	size_t ImpostorLibrary::Ready() const {
		return size_t(std::ranges::count(Entries, Stage::Accepted, [](const auto &entry) {
			return entry.second.State;
		}));
	}

	size_t ImpostorLibrary::Refused() const {
		return size_t(std::ranges::count(Entries, Stage::Refused, [](const auto &entry) {
			return entry.second.State;
		}));
	}

	size_t ImpostorLibrary::Held() const {
		return size_t(std::ranges::count_if(Entries, [](const auto &entry) {
			return entry.second.Atlas.Colour != nullptr;
		}));
	}

	uint64_t ImpostorLibrary::Bytes() const {
		return Held() * 3 * ImpostorBytes(IMPOSTOR_SIDE, IMPOSTOR_SIDE, IMPOSTOR_LEVELS);
	}

	uint64_t ImpostorLibrary::WorkBytes() const {
		if (RowDepth == nullptr) return 0;
		constexpr uint32_t WIDE = IMPOSTOR_SIDE * IMPOSTOR_SAMPLES, HIGH = IMPOSTOR_TILE * IMPOSTOR_SAMPLES;
		return 3 * ImpostorBytes(WIDE, HIGH, IMPOSTOR_SHRINKS) + ImpostorBytes(WIDE, HIGH, 1) +
			   6 * ImpostorBytes(IMPOSTOR_SIDE, IMPOSTOR_TILE, 1);
	}

	const ImpostorMatch *ImpostorLibrary::MatchOf(uint64_t key) const {
		const auto found = Entries.find(key);
		if (found == Entries.end()) return nullptr;
		const Stage stage = found->second.State;
		return stage == Stage::Accepted || stage == Stage::Refused ? &found->second.Match : nullptr;
	}

	void ImpostorLibrary::Bind(SDL_GPURenderPass *pass, const ImpostorAtlas &atlas) const {
		const std::array<SDL_GPUTextureSamplerBinding, 3> images{
			{{atlas.Colour, Clamp}, {atlas.Surface, Clamp}, {atlas.Traits, Clamp}}
		};
		SDL_BindGPUFragmentSamplers(pass, 0, images.data(), Uint32(images.size()));
	}

	// --- Resources ------------------------------------------------------------

	bool ImpostorLibrary::Load(RendererAccess::Impl &state) {
		if (Tried) return CheckPipeline != nullptr && Clamp != nullptr;
		Tried = true;
		SDL_GPUSamplerCreateInfo sampler{};
		sampler.min_filter = sampler.mag_filter = SDL_GPU_FILTER_LINEAR;
		sampler.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
		sampler.address_mode_u = sampler.address_mode_v = sampler.address_mode_w =
			SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		sampler.max_lod = float(IMPOSTOR_LEVELS);
		Clamp = SDL_CreateGPUSampler(state.Device, &sampler);

		SDL_GPUShader *const vertex =
			state.LoadShader("impostor-check.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 2);
		SDL_GPUShader *const fragment =
			state.LoadShader("impostor-check.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 0);
		if (vertex != nullptr && fragment != nullptr) {
			SDL_GPUColorTargetDescription colour{};
			colour.format = IMPOSTOR_FORMATS[0];
			SDL_GPUGraphicsPipelineCreateInfo info{};
			info.vertex_shader = vertex;
			info.fragment_shader = fragment;
			info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			info.target_info.color_target_descriptions = &colour;
			info.target_info.num_color_targets = 1;
			CheckPipeline = SDL_CreateGPUGraphicsPipeline(state.Device, &info);
		}
		state.Graphics.ReleaseShader(vertex);
		state.Graphics.ReleaseShader(fragment);
		if (CheckPipeline == nullptr || Clamp == nullptr) {
			ENGINE_WARN("impostors: far meshes keep their coarsest level: {}", SDL_GetError());
			return false;
		}
		return true;
	}

	bool ImpostorLibrary::LoadWork(RendererAccess::Impl &state) {
		if (RowDepth != nullptr) return true;
		constexpr uint32_t WIDE = IMPOSTOR_SIDE * IMPOSTOR_SAMPLES, HIGH = IMPOSTOR_TILE * IMPOSTOR_SAMPLES;
		bool made = true;
		for (size_t image = 0; image < RowImages.size(); ++image) {
			RowImages[image] = ImpostorImage(
				state.Device, IMPOSTOR_FORMATS[image], IMPOSTOR_DRAWN, WIDE, HIGH, IMPOSTOR_SHRINKS
			);
			made = made && RowImages[image] != nullptr;
		}
		for (SDL_GPUTexture **picture : {&MeshPicture, &ImpostorPicture, &CoarsePicture}) {
			*picture = ImpostorImage(
				state.Device, IMPOSTOR_FORMATS[0], IMPOSTOR_DRAWN, IMPOSTOR_SIDE, IMPOSTOR_TILE, 1
			);
			made = made && *picture != nullptr;
		}
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		info.size = 3 * IMPOSTOR_SIDE * IMPOSTOR_TILE * 4;
		Readback = gpu::CreateTransferBuffer(state.Device, &info);
		RowDepth = ImpostorImage(
			state.Device, state.DepthFormat, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET, WIDE, HIGH, 1
		);
		if (made && Readback != nullptr && RowDepth != nullptr) return true;
		ENGINE_WARN("impostors: no room to bake in: {}", SDL_GetError());
		ReleaseWork(state.Device);
		return false;
	}

	void ImpostorLibrary::ReleaseWork(SDL_GPUDevice *device) {
		for (SDL_GPUTexture *&image : RowImages)
			DropImage(device, image);
		DropImage(device, RowDepth);
		DropImage(device, MeshPicture);
		DropImage(device, ImpostorPicture);
		DropImage(device, CoarsePicture);
		if (Fence != nullptr) SDL_ReleaseGPUFence(device, std::exchange(Fence, nullptr));
		if (Readback != nullptr) gpu::ReleaseTransferBuffer(device, std::exchange(Readback, nullptr));
	}

	void ImpostorLibrary::DropAtlas(SDL_GPUDevice *device, ImpostorAtlas &atlas) {
		for (SDL_GPUTexture **image : {&atlas.Colour, &atlas.Surface, &atlas.Traits})
			DropImage(device, *image);
	}

	bool ImpostorLibrary::Full() const {
		return Held() >= MAXIMUM_IMPOSTORS && std::ranges::none_of(Entries, [&](const auto &entry) {
				   return entry.second.Atlas.Colour != nullptr && entry.second.Used < Frame;
			   });
	}

	bool ImpostorLibrary::Room(SDL_GPUDevice *device) {
		if (Held() < MAXIMUM_IMPOSTORS) return true;
		if (Full()) return false;
		const auto oldest = std::ranges::min_element(Entries, {}, [](const auto &entry) {
			return entry.second.Atlas.Colour != nullptr ? entry.second.Used : UINT64_MAX;
		});
		DropAtlas(device, oldest->second.Atlas);
		Entries.erase(oldest);
		return true;
	}

	bool ImpostorLibrary::Yield(const ImpostorSubject &subject) {
		const auto saves = [&](const Entry &entry) {
			return entry.WorthAt + IMPOSTOR_WORTH_FRAMES < Frame ? 0.0 : entry.Worth;
		};
		Entry *least = nullptr;
		for (auto &[key, entry] : Entries) {
			if (entry.State != Stage::Accepted || entry.Atlas.Colour == nullptr) continue;
			if (least == nullptr || saves(entry) < saves(*least)) least = &entry;
		}
		// Twice as much, so two that save about the same do not take turns.
		if (least == nullptr || saves(*least) * 2.0 >= subject.Worth) return false;
		least->Yields = true;
		return true;
	}

	// --- Baking ---------------------------------------------------------------

	bool ImpostorLibrary::DrawRow(
		SDL_GPUCommandBuffer *command,
		const ImpostorSubject &subject,
		const ImpostorSubject::Drawer &draw,
		const ImpostorBox &box,
		std::span<const ImpostorAxes> axes
	) {
		const uint64_t triangles = subject.Mesh->Whole.IndexCount / 3;
		const uint32_t views = ImpostorViewsAFrame(triangles, uint32_t(axes.size()) - Column);
		std::array<SDL_GPUColorTargetInfo, 3> targets{};
		for (size_t image = 0; image < targets.size(); ++image) {
			targets[image].texture = RowImages[image];
			targets[image].load_op = Column == 0 ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
			targets[image].store_op = SDL_GPU_STOREOP_STORE;
			targets[image].cycle = Column == 0;
		}
		SDL_GPUDepthStencilTargetInfo depth{};
		depth.texture = RowDepth;
		depth.clear_depth = OwnDepth::EMPTY;
		depth.load_op = SDL_GPU_LOADOP_CLEAR;
		depth.store_op = SDL_GPU_STOREOP_DONT_CARE;
		depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
		depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		depth.cycle = true;
		SDL_GPURenderPass *const pass =
			SDL_BeginGPURenderPass(command, targets.data(), Uint32(targets.size()), &depth);
		if (pass == nullptr) return false;
		const bool drawn = draw(command, pass, box, axes.subspan(Column, views), Column);
		SDL_EndGPURenderPass(pass);
		if (!drawn) return false;
		Drawn = triangles * views;
		Column += views;
		if (Column < axes.size()) return true;
		for (SDL_GPUTexture *const image : RowImages)
			SDL_GenerateMipmapsForGPUTexture(command, image);
		return true;
	}

	bool ImpostorLibrary::Bake(
		RendererAccess::Impl &state, SDL_GPUCommandBuffer *command, const ImpostorSubject &subject
	) {
		Entry &entry = Entries[subject.Key];
		ImpostorAtlas &atlas = entry.Atlas;
		atlas.Revision = Frame;
		if (atlas.Colour == nullptr) {
			const std::array<SDL_GPUTexture **, 3> images{&atlas.Colour, &atlas.Surface, &atlas.Traits};
			for (size_t image = 0; image < images.size(); ++image)
				*images[image] = ImpostorImage(
					state.Device,
					IMPOSTOR_FORMATS[image],
					IMPOSTOR_DRAWN,
					IMPOSTOR_SIDE,
					IMPOSTOR_SIDE,
					IMPOSTOR_LEVELS
				);
			if (atlas.Colour == nullptr || atlas.Surface == nullptr || atlas.Traits == nullptr) {
				ENGINE_WARN("impostors: no room for an atlas: {}", SDL_GetError());
				return false;
			}
		}
		if (!Boxed) {
			// A frame that reads vertices draws nothing yet.
			Drawn = 0;
			Boxed = Reader.Read(state.Meshes, *subject.Mesh, IMPOSTOR_FRAME_VERTICES);
			if (!Boxed) return true;
			atlas.Box = Reader.Box;
		}
		std::array<ImpostorAxes, IMPOSTOR_VIEWS> axes;
		for (uint32_t column = 0; column < IMPOSTOR_VIEWS; ++column)
			axes[column] = ImpostorAxesAt({float(column), float(Row)});
		if (!DrawRow(command, subject, subject.Draw, atlas.Box, axes)) return false;
		if (Column < IMPOSTOR_VIEWS) return true;
		Column = 0;
		SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
		if (copy == nullptr) return false;
		const std::array<SDL_GPUTexture *, 3> into{atlas.Colour, atlas.Surface, atlas.Traits};
		for (size_t image = 0; image < into.size(); ++image) {
			SDL_GPUTextureLocation from{}, to{};
			from.texture = RowImages[image];
			from.mip_level = IMPOSTOR_SHRINKS - 1;
			to.texture = into[image];
			to.y = Row * IMPOSTOR_TILE;
			SDL_CopyGPUTextureToTexture(copy, &from, &to, IMPOSTOR_SIDE, IMPOSTOR_TILE, 1, false);
		}
		SDL_EndGPUCopyPass(copy);
		if (++Row < IMPOSTOR_VIEWS) return true;
		for (SDL_GPUTexture *const image : into)
			SDL_GenerateMipmapsForGPUTexture(command, image);
		entry.State = Stage::Checking;
		Count(RenderCounter::ImpostorBakes, 1);
		return true;
	}

	bool ImpostorLibrary::Check(SDL_GPUCommandBuffer *command, const ImpostorSubject &subject) {
		const ImpostorAtlas &atlas = Entries[subject.Key].Atlas;
		static const std::array<ImpostorAxes, IMPOSTOR_VIEWS> PROBES = ImpostorProbes();
		// The row of the mesh, then the row of the coarser one.
		const bool coarse = Row > IMPOSTOR_VIEWS;
		if (coarse && !subject.DrawCoarse) {
			// It went away meanwhile.
			Checked = true;
			return true;
		}
		if (!DrawRow(command, subject, coarse ? subject.DrawCoarse : subject.Draw, atlas.Box, PROBES))
			return false;
		if (Column < IMPOSTOR_VIEWS) return true;
		Column = 0;
		++Row;
		Beside = coarse;
		Checked = coarse || !subject.DrawCoarse;
		SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
		if (copy == nullptr) return false;
		SDL_GPUTextureLocation from{}, to{};
		from.texture = RowImages[0];
		from.mip_level = IMPOSTOR_SHRINKS - 1;
		to.texture = coarse ? CoarsePicture : MeshPicture;
		SDL_CopyGPUTextureToTexture(copy, &from, &to, IMPOSTOR_SIDE, IMPOSTOR_TILE, 1, false);
		SDL_EndGPUCopyPass(copy);
		if (coarse) return true;

		SDL_GPUColorTargetInfo target{};
		target.texture = ImpostorPicture;
		target.load_op = SDL_GPU_LOADOP_CLEAR;
		target.store_op = SDL_GPU_STOREOP_STORE;
		SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(command, &target, 1, nullptr);
		if (pass == nullptr) return false;
		SDL_BindGPUGraphicsPipeline(pass, CheckPipeline);
		Bind(pass, atlas);
		ImpostorCheckUniforms uniforms;
		for (size_t probe = 0; probe < PROBES.size(); ++probe)
			uniforms.Eyes[probe] = glm::vec4(PROBES[probe].Direction, 0.0f);
		SDL_PushGPUVertexUniformData(command, 0, &uniforms, sizeof(uniforms));
		const ImpostorLookUniforms look;
		SDL_PushGPUVertexUniformData(command, 1, &look, sizeof(look));
		SDL_DrawGPUPrimitives(pass, 6, IMPOSTOR_VIEWS, 0, 0);
		SDL_EndGPURenderPass(pass);
		return true;
	}

	void ImpostorLibrary::Settle(RendererAccess::Impl &state) {
		constexpr uint32_t PICTURE = IMPOSTOR_SIDE * IMPOSTOR_TILE * 4;
		const auto found = Entries.find(Making);
		if (Fence == nullptr) {
			// The check was submitted with an earlier frame, so a command of its own
			// reads what that one drew.
			SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(state.Device);
			if (command == nullptr) return;
			SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
			if (copy == nullptr) {
				SDL_CancelGPUCommandBuffer(command);
				return;
			}
			const std::array pictures{MeshPicture, ImpostorPicture, CoarsePicture};
			for (uint32_t at = 0; at < (Beside ? 3u : 2u); ++at) {
				SDL_GPUTextureRegion region{};
				region.texture = pictures[at];
				region.w = IMPOSTOR_SIDE;
				region.h = IMPOSTOR_TILE;
				region.d = 1;
				SDL_GPUTextureTransferInfo into{};
				into.transfer_buffer = Readback;
				into.offset = at * PICTURE;
				gpu::DownloadTexture(copy, &region, &into, PICTURE, "impostor check");
			}
			SDL_EndGPUCopyPass(copy);
			Fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
			if (Fence == nullptr) Abandon();
			return;
		}
		if (!SDL_QueryGPUFence(state.Device, Fence)) return;
		SDL_ReleaseGPUFence(state.Device, std::exchange(Fence, nullptr));
		const auto *const bytes =
			static_cast<const uint8_t *>(SDL_MapGPUTransferBuffer(state.Device, Readback, false));
		if (bytes == nullptr || found == Entries.end()) {
			if (bytes != nullptr) SDL_UnmapGPUTransferBuffer(state.Device, Readback);
			Abandon();
			return;
		}
		const ImpostorMatch match =
			CompareImpostor({bytes, PICTURE}, {bytes + PICTURE, PICTURE}, IMPOSTOR_SIDE, IMPOSTOR_TILE);
		const ImpostorMatch coarse =
			Beside ? CompareImpostor(
						 {bytes, PICTURE}, {bytes + 2 * PICTURE, PICTURE}, IMPOSTOR_SIDE, IMPOSTOR_TILE
					 )
				   : ImpostorMatch{};
		SDL_UnmapGPUTransferBuffer(state.Device, Readback);
		Answer(match, coarse);
		ENGINE_DEBUG(
			"impostors: {} a mesh: outline {:.3f}, worst {:.3f}, colour {:.4f}, shade {:.3f}, worst {:.3f}, "
			"cover {:.3f}; its coarser mesh: outline {:.3f}, worst {:.3f}, colour {:.4f}, shade {:.3f}, "
			"cover {:.3f}",
			found->second.Shown ? "accepted" : (found->second.Shades ? "only shades with" : "refused"),
			match.Outline,
			match.Worst,
			match.Colour,
			match.Shade,
			match.WorstShade,
			match.Cover,
			coarse.Outline,
			coarse.Worst,
			coarse.Colour,
			coarse.Shade,
			coarse.Cover
		);
	}

	void ImpostorLibrary::Answer(const ImpostorMatch &match, const ImpostorMatch &coarse) {
		Entry &entry = Entries[Making];
		entry.Match = match;
		entry.Settled = Frame;
		entry.Shown = AcceptsImpostor(match) || ReplacesMesh(match, coarse);
		entry.State = entry.Shown ? Stage::Accepted : Stage::Refused;
		entry.Shades = !entry.Shown && AcceptsImpostorShade(match) && entry.Shaded != 0 &&
					   entry.Shaded + IMPOSTOR_WORK_FRAMES >= Frame;
		Making = 0;
		Rewind();
	}

	void ImpostorLibrary::Rewind() {
		Row = Column = 0;
		Boxed = Beside = Checked = false;
		Reader = {};
	}

	void ImpostorLibrary::Abandon() {
		if (const auto found = Entries.find(Making); found != Entries.end())
			found->second.State = Stage::Baking;
		Making = 0;
		Rewind();
	}

	void ImpostorLibrary::Submitted(const void *command, bool reached) {
		if (Recorded == nullptr || (command != nullptr && command != Recorded)) return;
		Recorded = nullptr;
		// What was drawn never arrived, so it is drawn again from the first row.
		if (!reached) Abandon();
	}

	void ImpostorLibrary::Step(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command) {
		if (Worked == Frame) return;
		ENGINE_PROFILE_CAT("bake impostors", core::ProfileCategory::Render);
		const auto making = Entries.find(Making);
		if (Making != 0 && making == Entries.end()) Abandon();
		// A drawn check is finished whether its mesh is still in view or not.
		if (Making != 0 && making->second.State == Stage::Checking && Checked) {
			Worked = MadeAt = Frame;
			if (Recorded == nullptr) Settle(state);
			return;
		}
		// What is known to be good for shade alone comes after everything that may be
		// shown, and only into a place nobody uses. Two that both wait would otherwise
		// take one place from each other for ever.
		const auto shades = [&](const ImpostorSubject &subject) {
			const auto found = Entries.find(subject.Key);
			return found != Entries.end() && found->second.State == Stage::Refused &&
				   found->second.Recipe == subject.Recipe && found->second.Mesh == subject.Mesh->Revision;
		};
		if (Full() || !std::ranges::all_of(Wanted, shades)) std::erase_if(Wanted, shades);
		if (Wanted.empty()) {
			if (RowDepth != nullptr && Frame > MadeAt + IMPOSTOR_WORK_FRAMES) {
				Abandon();
				ReleaseWork(state.Device);
			}
			return;
		}
		Stuck = !Load(state) || !LoadWork(state);
		if (Stuck) return;
		// What was started is finished first, while something still wants it. Another
		// view of the frame may, or the next frame.
		auto subject = std::ranges::find(Wanted, Making, &ImpostorSubject::Key);
		if (Making != 0 && subject == Wanted.end() && Frame <= MadeAt + IMPOSTOR_WAIT_FRAMES) return;
		if (Making == 0 || subject == Wanted.end()) {
			Abandon();
			subject = std::ranges::max_element(Wanted, {}, &ImpostorSubject::Worth);
		}
		Entry *entry = nullptr;
		if (const auto found = Entries.find(subject->Key); found != Entries.end()) entry = &found->second;
		const bool changed =
			entry != nullptr && (entry->Recipe != subject->Recipe || entry->Mesh != subject->Mesh->Revision);
		if (Making == 0 || changed) {
			if ((entry == nullptr || entry->Atlas.Colour == nullptr) && !Room(state.Device)) {
				// What only casts shade leaves its place to what may be seen, from the next
				// view on.
				const auto shade = std::ranges::find_if(Entries, [](const auto &held) {
					return held.second.State == Stage::Refused && held.second.Shades;
				});
				if (shade != Entries.end()) shade->second.Shades = false;
				Stuck = shade == Entries.end() && !Yield(*subject);
				return;
			}
			Entry &started = Entries[subject->Key];
			started.State = Stage::Baking;
			if (started.Mesh != subject->Mesh->Revision) started.Shown = started.Shades = false;
			started.Recipe = subject->Recipe;
			started.Mesh = subject->Mesh->Revision;
			started.Used = Frame;
			started.Worth = subject->Worth;
			started.WorthAt = Frame;
			Making = subject->Key;
			Rewind();
		}
		Worked = MadeAt = Frame;
		Recorded = GpuCommandIdentity(command);
		const bool whole = Entries[Making].State == Stage::Checking;
		const bool done = whole ? Check(command, *subject) : Bake(state, command, *subject);
		if (!done) Answer({});
	}

	void ImpostorLibrary::Release(SDL_GPUDevice *device) {
		for (auto &[key, entry] : Entries)
			DropAtlas(device, entry.Atlas);
		Entries.clear();
		Wanted.clear();
		Making = 0;
		Rewind();
		Recorded = nullptr;
		ReleaseWork(device);
		if (CheckPipeline != nullptr)
			SDL_ReleaseGPUGraphicsPipeline(device, std::exchange(CheckPipeline, nullptr));
		if (Clamp != nullptr) SDL_ReleaseGPUSampler(device, std::exchange(Clamp, nullptr));
		Tried = false;
	}

	void ReleaseImpostors(RendererAccess::Impl &state) {
		if (state.Impostors == nullptr) return;
		state.Impostors->Release(state.Device);
		state.Impostors.reset();
	}

	uint64_t ImpostorWorkSignature(const RendererAccess::Impl &state) {
		return state.Impostors == nullptr ? 0 : state.Impostors->WorkSignature();
	}
}
