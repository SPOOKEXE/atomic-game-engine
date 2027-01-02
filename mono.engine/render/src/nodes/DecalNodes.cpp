// The `decals` node: projected decals painted on the surface images between the
// g-buffer and the lighting, so a painted point is lit, reflected and shadowed as
// the surface it is on.
//
// One box per decal, its far faces drawn against the scene depth. `decal.frag`
// finds the surface point behind each pixel and blends into the four images in
// place. The normals are copied first, because a decal is cut by the angle of the
// surface under it and an image cannot be read while it is drawn on.
//
// Mirrors and wormhole cubes are drawn by the forward shaders and have no surface
// images. `PaintCaptureDecals` lights the decals itself and lays them over those
// pictures, between their opaque surfaces and what is blended over them.
//
// `DecalPack.hpp` does the choosing. A view that sees no decal records nothing, and
// a world without one never allocates.

#include "DecalPack.hpp"
#include "InstanceMask.hpp"
#include "RenderTypes.hpp"
#include "RendererAccess.hpp"
#include "SceneDepth.hpp"
#include "capture/ViewRecording.hpp"
#include "pipeline/RenderCounters.hpp"
#include "resources/RowBuffer.hpp"
#include "terrain/TerrainDevice.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/render/View.hpp>
#include <engine/render/terrain/TerrainView.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace engine::render {
	namespace {
		// `decal.vert`'s uniform block.
		struct DecalBatchUniforms {
			PassClip EyeViewProjection;
			glm::vec4 Eye{};
			glm::uvec4 First{};
		};

		// `decal.frag`'s.
		struct DecalPassUniforms {
			PixelRays Rays;
			glm::vec4 Eye{};
			glm::vec4 Flags{};
		};
		static_assert(sizeof(DecalPassUniforms) == 128, "std140 layout of decal.frag's block");

		constexpr uint32_t BOX_VERTICES = 36;

		// The images a decal paints, in the order the shader writes them.
		constexpr std::array PAINTED{"albedo", "normal", "material", "emissive"};

		SDL_GPUColorTargetBlendState WeightedBlend(SDL_GPUColorComponentFlags channels) {
			SDL_GPUColorTargetBlendState blend{};
			blend.enable_blend = true;
			blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
			blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
			blend.color_blend_op = SDL_GPU_BLENDOP_ADD;
			blend.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
			blend.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
			blend.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
			blend.enable_color_write_mask = true;
			blend.color_write_mask = channels;
			return blend;
		}

		DecalGround GroundOf(const RendererAccess::Impl &state, const View &view) {
			if (view.Terrain == nullptr || state.Terrain == nullptr) return {};
			DecalGround ground = state.Terrain->DetailOf(*view.Terrain);
			ground.Source = view.Terrain->Source;
			ground.Tags = view.Terrain->Tags;
			return ground;
		}
	}

	// What decals keep between frames.
	struct DecalResources {
		// The rows one view slot last uploaded.
		struct Slot {
			RowBuffer Rows;
			std::vector<DecalRow> Held;
			DecalChoice Choice;
		};

		// Consecutive rows with the same maps, all of which repeat or none.
		struct Batch {
			uint32_t First = 0;
			uint32_t Count = 0;
			std::array<SDL_GPUTexture *, 5> Maps{};
			bool Tiled = false;
		};

		SDL_GPUDevice *Device = nullptr;
		std::vector<Slot> Slots;
		// Whether it was said that a view sees more decals than it draws.
		bool ToldOfMore = false;
		// The rows of whichever capture is being drawn.
		RowBuffer CaptureRows;
		RowStaging Staging;
		TargetPipeline Pipeline;
		bool PipelineTried = false;
		TargetPipeline CapturePipeline;
		bool CapturePipelineTried = false;
		// Decal pictures end at the box, so the shared sampler's repeat would bring
		// the far side's colour round the edge.
		SDL_GPUSampler *Sampler = nullptr;
		// For those with a `TileSize`, whose pictures have no end.
		SDL_GPUSampler *TiledSampler = nullptr;
		SDL_GPUTexture *Normals = nullptr;
		SDL_GPUTextureFormat NormalsFormat = SDL_GPU_TEXTUREFORMAT_INVALID;
		uint32_t Width = 0;
		uint32_t Height = 0;

		std::vector<VisibleDecal> Visible;
		DecalReceiverPlan Receivers;
		std::vector<DecalRow> Rows;
		std::vector<Batch> Batches;

		static DecalResources &Of(RendererAccess::Impl &state) {
			if (!state.Decals) {
				state.Decals = std::make_shared<DecalResources>();
				state.Decals->Device = state.Device;
			}
			return *state.Decals;
		}

		DecalResources() = default;
		DecalResources(const DecalResources &) = delete;
		DecalResources &operator=(const DecalResources &) = delete;
		~DecalResources() {
			if (Device == nullptr) return;
			for (Slot &slot : Slots)
				slot.Rows.Release(Device);
			CaptureRows.Release(Device);
			Staging.Release(Device);
			if (Normals != nullptr) gpu::ParkTarget(Device, Normals);
			if (Sampler != nullptr) SDL_ReleaseGPUSampler(Device, Sampler);
			if (TiledSampler != nullptr) SDL_ReleaseGPUSampler(Device, TiledSampler);
		}

		bool EnsurePipeline(
			RendererAccess::Impl &state,
			std::span<const SDL_GPUTextureFormat> images,
			SDL_GPUTextureFormat depth
		) {
			if (PipelineTried) return Pipeline != nullptr && EnsureSampler();
			PipelineTried = true;
			SDL_GPUShader *vertex = state.LoadShader("decal.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 1);
			SDL_GPUShader *fragment = state.LoadShader("decal.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 8, 1, 1);
			if (vertex != nullptr && fragment != nullptr) {
				constexpr SDL_GPUColorComponentFlags RG = SDL_GPU_COLORCOMPONENT_R | SDL_GPU_COLORCOMPONENT_G;
				constexpr SDL_GPUColorComponentFlags RGB = RG | SDL_GPU_COLORCOMPONENT_B;
				std::array<SDL_GPUColorTargetDescription, PAINTED.size()> targets{};
				for (size_t image = 0; image < targets.size(); ++image) {
					targets[image].format = images[image];
					// Occlusion and specular stay the surface's own.
					targets[image].blend_state = WeightedBlend(image == 2 ? RG : RGB);
				}
				targets[3].blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;

				SDL_GPUGraphicsPipelineCreateInfo info{};
				info.vertex_shader = vertex;
				info.fragment_shader = fragment;
				info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
				info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
				info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_FRONT;
				info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
				// A box that reaches past the far plane still paints what is before it.
				info.rasterizer_state.enable_depth_clip = false;
				info.depth_stencil_state.enable_depth_test = true;
				info.depth_stencil_state.compare_op = SceneDepth::FARTHER_OR_SAME;
				info.target_info.color_target_descriptions = targets.data();
				info.target_info.num_color_targets = static_cast<uint32_t>(targets.size());
				info.target_info.has_depth_stencil_target = true;
				info.target_info.depth_stencil_format = depth;
				Pipeline = state.Graphics.Create(info);
				if (Pipeline == nullptr) ENGINE_ERROR("decal pipeline: {}", SDL_GetError());
			}
			state.Graphics.ReleaseShader(vertex);
			state.Graphics.ReleaseShader(fragment);
			return Pipeline != nullptr && EnsureSampler();
		}

		// The pipeline of `PaintCaptureDecals`. A capture's depth is read by the shader,
		// so its pass has none.
		bool EnsureCapturePipeline(RendererAccess::Impl &state, SDL_GPUTextureFormat colour) {
			if (CapturePipelineTried) return CapturePipeline != nullptr && EnsureSampler();
			CapturePipelineTried = true;
			SDL_GPUShader *vertex = state.LoadShader("decal.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 1);
			SDL_GPUShader *fragment =
				state.LoadShader("decal-capture.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 9, 2, 2);
			if (vertex != nullptr && fragment != nullptr) {
				SDL_GPUColorTargetDescription target{};
				target.format = colour;
				target.blend_state = WeightedBlend(
					SDL_GPU_COLORCOMPONENT_R | SDL_GPU_COLORCOMPONENT_G | SDL_GPU_COLORCOMPONENT_B
				);
				target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
				SDL_GPUGraphicsPipelineCreateInfo info{};
				info.vertex_shader = vertex;
				info.fragment_shader = fragment;
				info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
				info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
				// The far faces, as for a view. A capture's camera is moved, not mirrored.
				info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_FRONT;
				info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
				info.rasterizer_state.enable_depth_clip = false;
				info.target_info.color_target_descriptions = &target;
				info.target_info.num_color_targets = 1;
				CapturePipeline = state.Graphics.Create(info);
				if (CapturePipeline == nullptr) ENGINE_ERROR("decal capture pipeline: {}", SDL_GetError());
			}
			state.Graphics.ReleaseShader(vertex);
			state.Graphics.ReleaseShader(fragment);
			return CapturePipeline != nullptr && EnsureSampler();
		}

		bool EnsureSampler() {
			if (Sampler != nullptr && TiledSampler != nullptr) return true;
			SDL_GPUSamplerCreateInfo sampler{};
			sampler.min_filter = SDL_GPU_FILTER_LINEAR;
			sampler.mag_filter = SDL_GPU_FILTER_LINEAR;
			sampler.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
			sampler.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
			sampler.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
			sampler.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
			// Floors are mostly seen at a slant.
			sampler.enable_anisotropy = true;
			sampler.max_anisotropy = 4.0f;
			sampler.max_lod = 32.0f;
			if (Sampler == nullptr) Sampler = SDL_CreateGPUSampler(Device, &sampler);
			sampler.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
			sampler.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
			if (TiledSampler == nullptr) TiledSampler = SDL_CreateGPUSampler(Device, &sampler);
			return Sampler != nullptr && TiledSampler != nullptr;
		}

		bool EnsureNormals(SDL_GPUTextureFormat format, uint32_t width, uint32_t height) {
			if (Normals != nullptr && NormalsFormat == format && Width == width && Height == height)
				return true;
			if (Normals != nullptr) gpu::ParkTarget(Device, Normals);
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D;
			info.format = format;
			info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
			info.width = width;
			info.height = height;
			info.layer_count_or_depth = 1;
			info.num_levels = 1;
			Normals = gpu::TakeTarget(Device, &info);
			if (Normals == nullptr) {
				ENGINE_ERROR("decals: could not allocate {}x{} normals: {}", width, height, SDL_GetError());
				return false;
			}
			NormalsFormat = format;
			Width = width;
			Height = height;
			return true;
		}

		// Fills `Rows` and `Batches` from `Visible`.
		void Pack(const RendererAccess::Impl &state, const effects::DecalFrame &frame) {
			Rows.clear();
			Batches.clear();
			std::array<core::Name, 5> bound{};
			std::array<SDL_GPUTexture *, 5> textures{};
			core::Name sheetOwner;
			core::Name sheet;
			// A pool of stamps is a few decals many times over, so what one decal looks
			// like is worked out once for each run of it.
			const effects::DecalInstance *last = nullptr;
			DecalRow row;
			bool shows = false;
			for (const VisibleDecal &visible : Visible) {
				const effects::DecalInstance &decal = frame.Instances[visible.Index];
				if (last == nullptr || !effects::SameDecalLook(*last, decal)) {
					const std::array maps = DecalMaps(decal);
					const bool tiled = decal.TileSize > 0.0f;
					if (last == nullptr || maps != bound || tiled != Batches.back().Tiled) {
						bound = maps;
						sheet = {};
						for (size_t map = 0; map < maps.size(); ++map) {
							textures[map] = nullptr;
							if (!maps[map].IsValid()) continue;
							const core::Name owner = state.TextureContentOwnerWithFallback(
								maps[map],
								state.ActiveContentOwner,
								state.ActiveLocalImageGraphWorld,
								state.ActiveImageGraphWorld
							);
							textures[map] = state.Textures.Find(maps[map], owner);
							if (!sheet.IsValid() && textures[map] != nullptr) {
								sheet = maps[map];
								sheetOwner = owner;
							}
						}
						Batches.push_back(
							{.First = static_cast<uint32_t>(Rows.size()),
							 .Count = 0,
							 .Maps = textures,
							 .Tiled = tiled}
						);
					}
					last = &decal;
					row = PackDecalLook(decal);
					row.Classes = Receivers.ClassesOf(decal);
					// Its shape is in the picture, so without it the whole box would show.
					shows = !(decal.ColourMap.IsValid() && textures[0] == nullptr) &&
							row.Classes != glm::uvec4{0u};
					for (size_t map = 0; map < textures.size(); ++map)
						if (textures[map] != nullptr) row.Maps.x |= 1u << map;
					// A decal with no normal of its own must not put the surface's back over
					// one that lies under it.
					if (textures[1] == nullptr && decal.Flatness <= 0.0f) row.Surface.z = 0.0f;
					if (sheet.IsValid()) {
						const FlipbookCell cell =
							state.Textures.CellOf(sheet, state.AnimationSeconds, sheetOwner);
						row.Cell.x = cell.Scale;
						row.Cell.y = cell.OffsetU;
						row.Cell.z = cell.OffsetV;
					}
				}
				if (!shows) continue;
				PlaceDecal(row, decal, visible);
				Rows.push_back(row);
				Batches.back().Count++;
			}
			std::erase_if(Batches, [](const Batch &batch) { return batch.Count == 0; });
		}

		// Draws every batch's boxes into an open pass whose rows and uniforms are bound.
		//
		// @param images What the shader reads before the decals' own maps.
		void Draw(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			const glm::mat4 &viewProjection,
			const core::Vector3 &eye,
			std::span<const SDL_GPUTextureSamplerBinding> images,
			FrameResult &result
		) const {
			DecalBatchUniforms uniforms{
				PassClip::OfScene(
					glm::mat4(glm::translate(glm::dmat4(viewProjection), glm::dvec3{eye.X, eye.Y, eye.Z}))
				),
				{eye.X, eye.Y, eye.Z, 0.0f},
				{}
			};
			std::array<SDL_GPUTextureSamplerBinding, 9> bindings{};
			std::ranges::copy(images, bindings.begin());
			for (const Batch &batch : Batches) {
				uniforms.First.x = batch.First;
				SDL_PushGPUVertexUniformData(command, 0, &uniforms, sizeof(uniforms));
				for (size_t map = 0; map < batch.Maps.size(); ++map)
					bindings[images.size() + map] = {
						batch.Maps[map] != nullptr ? batch.Maps[map] : state.FallbackTexture,
						batch.Tiled ? TiledSampler : Sampler
					};
				SDL_BindGPUFragmentSamplers(
					pass, 0, bindings.data(), static_cast<uint32_t>(images.size() + batch.Maps.size())
				);
				SDL_DrawGPUPrimitives(pass, BOX_VERTICES, batch.Count, 0, 0);
				result.DrawCalls++;
				result.Triangles += uint64_t(BOX_VERTICES / 3) * batch.Count;
			}
		}
	};

	bool ViewRecording::ShowsDecals() const {
		return Input.Source->Decals != nullptr && !Input.Source->Decals->Instances.empty() &&
			   GraphEnabled(core::Name("decals"));
	}

	bool ViewRecording::MarkDecalReceivers(
		const DecalReceiverPlan &receivers,
		const MaskedPicture &picture,
		uint32_t firstSlot,
		SDL_GPUTexture *&image
	) {
		image = nullptr;
		if (receivers.Count() == 0 && receivers.GroundMark() == 0) return true;
		const std::span<const uint8_t> marks = receivers.Marks();
		InstanceMask *const mask = PrepareInstanceMask(picture.Depth.Width, picture.Depth.Height);
		if (mask == nullptr || mask->Marks.size() < firstSlot + marks.size()) return false;
		std::ranges::copy(marks, mask->Marks.begin() + firstSlot);
		SDL_GPURenderPass *const pass = BeginInstanceMask(*mask, picture);
		if (pass == nullptr) return false;
		for (uint32_t mark = 1; mark <= receivers.Count(); ++mark)
			DrawInstanceMask(pass, *mask, picture, true, static_cast<uint8_t>(mark));
		if (receivers.GroundMark() != 0)
			DrawGroundMask(pass, picture, uint8_t(receivers.GroundMark()), receivers.Reach());
		SDL_EndGPURenderPass(pass);
		image = mask->Image;
		Count(RenderCounter::DecalsReceiverClasses, receivers.Count());
		Count(RenderCounter::DecalsRefusedReceivers, receivers.Refused());
		return true;
	}

	bool ViewRecording::RecordNodeDecals(const graph::RunContext &context) {
		const graph::Node *const node = Prepared.Pipeline->Graph.Find(context.Node);
		if (node == nullptr || OverpaintIdle(*node)) return true;
		std::array<Impl::NamedTexture, PAINTED.size()> images;
		std::array<SDL_GPUTextureFormat, PAINTED.size()> formats{};
		for (size_t image = 0; image < images.size(); ++image) {
			images[image] = ReadPort(context, core::Name(PAINTED[image]));
			if (!images[image].IsValid()) return true;
			formats[image] = images[image].Format;
		}
		const Impl::NamedTexture linear = ReadPort(context, core::Name("linear-depth"));
		const Impl::NamedTexture depth = ReadPort(context, core::Name("depth"));
		if (!linear.IsValid() || !depth.IsValid() || !HoldsDepth(depth.Format)) return true;
		ENGINE_PROFILE_CAT("decals", core::ProfileCategory::Render);

		DecalResources &resources = DecalResources::Of(*State);
		const effects::DecalFrame &frame = *Input.Source->Decals;
		const core::Vector3 eye = Input.CameraFrame.Position;
		const DecalView camera{
			Prepared.Matrices.ViewProjection,
			eye,
			Prepared.SceneWidth,
			Prepared.SceneHeight,
			Input.Viewer,
			GroundOf(*State, *Input.Source)
		};
		if (resources.Slots.size() <= Input.TargetSlot) resources.Slots.resize(Input.TargetSlot + 1);
		DecalResources::Slot &slot = resources.Slots[Input.TargetSlot];
		const DecalArea area = SelectDecals(frame, camera, resources.Visible, &slot.Choice);
		if (!slot.Choice.Drawn.empty() && !std::exchange(resources.ToldOfMore, true))
			ENGINE_WARN(
				"a view sees more than {} projected decals; only the nearest are drawn",
				MAXIMUM_VISIBLE_DECALS
			);
		if (resources.Visible.empty()) return true;
		const size_t opaque =
			Prepared.HaveInstances ? std::min<size_t>(Prepared.PlainOpaque, State->DrawOrder.size()) : 0;
		resources.Receivers.Build(
			frame.Instances,
			resources.Visible,
			State->SceneInstances,
			std::span<const uint32_t>(State->DrawOrder).first(opaque),
			Input.Source->WorldName,
			frame.World,
			camera.Ground
		);
		ENGINE_DELTA_ROWS("render.decals.pack", frame.Instances.size(), resources.Visible.size());
		resources.Pack(*State, frame);
		if (resources.Rows.empty()) return true;
		if (!resources.EnsurePipeline(*State, formats, depth.Format) ||
			!resources.EnsureNormals(images[1].Format, images[1].Width, images[1].Height))
			return true;

		EnterNamedPass(context.Name);
		for (const Impl::NamedTexture &image : images)
			InvalidateBackgroundTexture(image.Texture, context.Kind);

		const std::span<const std::byte> bytes = std::as_bytes(std::span<const DecalRow>(resources.Rows));
		if (slot.Held.size() != resources.Rows.size() ||
			std::memcmp(slot.Held.data(), resources.Rows.data(), bytes.size()) != 0) {
			slot.Held.clear();
			if (!resources.Staging.Upload(State->Device, Live.Command, slot.Rows, bytes, "decals")) {
				ENGINE_ERROR("decals: upload failed: {}", SDL_GetError());
				return false;
			}
			slot.Held = resources.Rows;
			Result.UploadedBytes += bytes.size();
			Count(RenderCounter::DecalsUploadBytes, bytes.size());
		}

		SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(Live.Command);
		if (copy == nullptr) return false;
		SDL_GPUTextureLocation from{};
		from.texture = images[1].Texture;
		from.x = area.X;
		from.y = area.Y;
		SDL_GPUTextureLocation into = from;
		into.texture = resources.Normals;
		SDL_CopyGPUTextureToTexture(copy, &from, &into, area.Width, area.Height, 1, false);
		SDL_EndGPUCopyPass(copy);

		SDL_GPUTexture *mask = nullptr;
		if (!MarkDecalReceivers(resources.Receivers, MaskedView(depth), Prepared.SceneCount, mask))
			return true;

		std::array<SDL_GPUColorTargetInfo, PAINTED.size()> targets{};
		for (size_t image = 0; image < targets.size(); ++image) {
			targets[image].texture = images[image].Texture;
			targets[image].load_op = SDL_GPU_LOADOP_LOAD;
			targets[image].store_op = SDL_GPU_STOREOP_STORE;
		}
		SDL_GPUDepthStencilTargetInfo scene{};
		scene.texture = depth.Texture;
		scene.load_op = SDL_GPU_LOADOP_LOAD;
		scene.store_op = SDL_GPU_STOREOP_STORE;
		scene.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
		scene.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(
			Live.Command, targets.data(), static_cast<uint32_t>(targets.size()), &scene
		);
		if (pass == nullptr) return false;
		SDL_SetGPUViewport(pass, &Prepared.SceneViewport);
		const SDL_Rect scissor{
			static_cast<int>(area.X),
			static_cast<int>(area.Y),
			static_cast<int>(area.Width),
			static_cast<int>(area.Height)
		};
		SDL_SetGPUScissor(pass, &scissor);
		State->Graphics.Bind(pass, resources.Pipeline, PackTargetFormats(formats, depth.Format));
		SDL_BindGPUVertexStorageBuffers(pass, 0, &slot.Rows.Buffer, 1);
		SDL_BindGPUFragmentStorageBuffers(pass, 0, &slot.Rows.Buffer, 1);
		// The clear value may be rounded by an image of half floats.
		const DecalPassUniforms uniforms{
			RaysOf(camera, Prepared.Uniforms.CameraDepth),
			{eye.X, eye.Y, eye.Z, Prepared.Uniforms.Planes.y * 0.9995f},
			{mask != nullptr ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f}
		};
		SDL_PushGPUFragmentUniformData(Live.Command, 0, &uniforms, sizeof(uniforms));
		const std::array surfaceImages{
			SDL_GPUTextureSamplerBinding{linear.Texture, State->Textures.PixelSampler()},
			SDL_GPUTextureSamplerBinding{resources.Normals, State->Textures.PixelSampler()},
			SDL_GPUTextureSamplerBinding{
				mask != nullptr ? mask : State->FallbackTexture, State->Textures.PixelSampler()
			}
		};
		resources.Draw(
			*State, Live.Command, pass, Prepared.Matrices.ViewProjection, eye, surfaceImages, Result
		);
		SDL_EndGPURenderPass(pass);
		Count(RenderCounter::DecalsDrawn, resources.Rows.size());
		return true;
	}

	PictureLighting ViewRecording::LightForwardPicture(
		const ForwardPicture &picture, const LightingUniforms &lighting
	) const {
		const core::Vector3 &eye = picture.Viewer.Position;
		const SDL_Rect &area = picture.Rows.Area;
		const auto weather = State->WeatherFieldOf(Input.World, Prepared.Pipeline->Name);
		const WeatherShadowLightingUniforms *const clouds =
			weather != nullptr && weather->Shadows.Texture != nullptr && lighting.CloudShadow.Receiver.w != 0
				? weather->Shadows.LightingFor(Live.Command)
				: nullptr;
		const ShadowBinding shadow = ShadowBindings();
		return {
			.Uniforms =
				{.ClipToEye = PassUnclip::OfScene(picture.Rows.ViewProjection, {eye.X, eye.Y, eye.Z}),
				 .LightViewProjection = PictureSun(),
				 .Eye = {eye.X, eye.Y, eye.Z, 0.0f},
				 .Area = {float(area.x), float(area.y), float(area.w), float(area.h)},
				 .Direction = lighting.Direction,
				 .Direct = lighting.Direct,
				 // As the view has it: hollows take no more of the sun here than there.
				 .Ambient = glm::vec4(glm::vec3(lighting.Ambient), Prepared.Uniforms.Ambient.w),
				 .OutdoorAmbient = lighting.OutdoorAmbient,
				 .FogColour = lighting.FogColour,
				 .Fog = lighting.Fog,
				 .Shadow = {lighting.Flags.x, lighting.Flags.y, 0.0f, 0.0f},
				 .CloudShadow = clouds != nullptr ? *clouds : WeatherShadowLightingUniforms{},
				 .Place = State->Place},
			.Lights = &Prepared.SceneLights,
			.Shadow = {shadow.Texture, shadow.Sampler},
			.Clouds =
				{clouds != nullptr ? weather->Shadows.Texture : State->FallbackTexture,
				 State->WeatherSampler},
			.WideSun = {
				State->BeamTexture != nullptr ? State->BeamTexture : State->FallbackTexture, shadow.Sampler
			},
		};
	}

	PictureLighting ViewRecording::LightForwardPicture(
		const glm::mat4 &viewProjection, const LightingUniforms &lighting
	) const {
		ForwardPicture picture;
		picture.Rows.ViewProjection = viewProjection;
		picture.Viewer.Position = {lighting.Eye.x, lighting.Eye.y, lighting.Eye.z};
		return LightForwardPicture(picture, lighting);
	}

	bool ViewRecording::PaintCaptureDecals(
		const ForwardPicture &picture, const LightingUniforms &lighting, SDL_GPURenderPass *&pass
	) {
		if (!ShowsDecals()) return true;
		const SDL_Rect &area = picture.Rows.Area;
		DecalResources &resources = DecalResources::Of(*State);
		const effects::DecalFrame &frame = *Input.Source->Decals;
		const DecalGround ground = GroundOf(*State, *Input.Source);
		const DecalArea touched = SelectDecals(
			frame,
			{picture.Rows.ViewProjection,
			 picture.Viewer.Position,
			 static_cast<uint32_t>(area.w),
			 static_cast<uint32_t>(area.h),
			 picture.Viewer,
			 ground},
			resources.Visible
		);
		if (resources.Visible.empty()) return true;
		ENGINE_PROFILE_CAT("capture decals", core::ProfileCategory::Portals);
		ENGINE_DELTA("render.decals.capture");
		// A capture draws the scene's own slots, which start the draw list.
		const size_t opaque = std::min<size_t>(Prepared.SceneOpaque, State->SceneOrder.size());
		resources.Receivers.Build(
			frame.Instances,
			resources.Visible,
			State->SceneInstances,
			std::span<const uint32_t>(State->SceneOrder).first(opaque),
			Input.Source->WorldName,
			frame.World,
			ground
		);
		resources.Pack(*State, frame);
		if (resources.Rows.empty() || !resources.EnsureCapturePipeline(*State, picture.Colour.Format))
			return true;

		SDL_EndGPURenderPass(pass);
		pass = nullptr;
		const std::span<const std::byte> bytes = std::as_bytes(std::span<const DecalRow>(resources.Rows));
		if (!resources.Staging.Upload(
				State->Device, Live.Command, resources.CaptureRows, bytes, "capture decals"
			)) {
			ENGINE_ERROR("capture decals: upload failed: {}", SDL_GetError());
			return false;
		}
		Result.UploadedBytes += bytes.size();
		Count(RenderCounter::DecalsUploadBytes, bytes.size());
		SDL_GPUTexture *mask = nullptr;
		if (!MarkDecalReceivers(resources.Receivers, picture.Rows, 0, mask)) return false;

		SDL_GPUColorTargetInfo target{};
		target.texture = picture.Colour.Texture;
		target.load_op = SDL_GPU_LOADOP_LOAD;
		target.store_op = SDL_GPU_STOREOP_STORE;
		SDL_GPURenderPass *const paint = SDL_BeginGPURenderPass(Live.Command, &target, 1, nullptr);
		if (paint == nullptr) return false;
		const SDL_GPUViewport viewport{
			static_cast<float>(area.x),
			static_cast<float>(area.y),
			static_cast<float>(area.w),
			static_cast<float>(area.h),
			0.0f,
			1.0f
		};
		const SDL_Rect scissor{
			area.x + static_cast<int>(touched.X),
			area.y + static_cast<int>(touched.Y),
			static_cast<int>(touched.Width),
			static_cast<int>(touched.Height)
		};
		SDL_SetGPUViewport(paint, &viewport);
		SDL_SetGPUScissor(paint, &scissor);
		State->Graphics.Bind(
			paint,
			resources.CapturePipeline,
			PackTargetFormats(picture.Colour.Format, SDL_GPU_TEXTUREFORMAT_INVALID)
		);
		SDL_BindGPUVertexStorageBuffers(paint, 0, &resources.CaptureRows.Buffer, 1);
		SDL_GPUBuffer *const read[]{resources.CaptureRows.Buffer, State->CrownRowsBound()};
		SDL_BindGPUFragmentStorageBuffers(paint, 0, read, 2);

		PictureLighting light = LightForwardPicture(picture, lighting);
		light.Uniforms.Eye.w = mask != nullptr ? 1.0f : 0.0f;
		light.Push(Live.Command);
		const std::array images{
			SDL_GPUTextureSamplerBinding{picture.Rows.Depth.Texture, State->Textures.PixelSampler()},
			SDL_GPUTextureSamplerBinding{
				mask != nullptr ? mask : State->FallbackTexture, State->Textures.PixelSampler()
			},
			light.Shadow,
			light.Clouds
		};
		resources.Draw(
			*State, Live.Command, paint, picture.Rows.ViewProjection, picture.Viewer.Position, images, Result
		);
		SDL_EndGPURenderPass(paint);
		Count(RenderCounter::DecalsDrawn, resources.Rows.size());

		pass = OpenScenePass(
			picture.Colour.Texture,
			picture.Rows.Depth.Texture,
			PackTargetFormats(picture.Colour.Format, picture.Rows.Depth.Format),
			false,
			&viewport,
			Prepared.SceneLights,
			nullptr,
			WorldColourTarget::Hdr,
			true,
			true,
			true
		);
		return pass != nullptr;
	}
}
