// The `velocity` and `upscale` nodes: how far everything moved since the last
// frame, and a scene drawn small built back up to the view's full size.
//
// `velocity` writes the camera's own motion over the whole image from depth and
// then redraws only the rows that moved, bent or deformed, the device's bodies while
// any moves and the plants the wind moves. `upscale` runs the method its node names;
// see `upscale/Upscaler.hpp` for what each needs.
//
// What a view remembers between frames is its `TemporalView`, which
// `ViewPreparation::OpenTemporalView` starts over after a cut.

#include "RenderTypes.hpp"
#include "RendererAccess.hpp"
#include "bodies/BodyField.hpp"
#include "capture/ViewRecording.hpp"
#include "foliage/FoliageDevice.hpp"
#include "groups/InstanceGroups.hpp"
#include "impostor/PartImpostors.hpp"
#include "upscale/TemporalViews.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>

#include <glm/gtc/matrix_inverse.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

namespace engine::render {
	namespace {
		// `velocity-camera.frag`.
		struct CameraVelocityUniforms {
			glm::mat4 Reprojection{1.0f};
			glm::vec4 Jitter{0.0f};
		};

		// `temporal-hints.comp`.
		struct HintUniforms {
			glm::mat4 Reprojection{1.0f};
			glm::vec4 Distance{0.0f}, Size{0.0f}, Jitter{0.0f}, Marked{0.0f}, Previous{0.0f};
		};

		// `temporal-upscale.comp`.
		struct AccumulateUniforms {
			glm::vec4 Drawn{0.0f}, Output{0.0f}, Jitter{0.0f};
		};

		// `upscale-sharpen.frag`.
		struct SharpenUniforms {
			glm::vec4 Settings{0.0f}, Drawn{0.0f};
		};

		glm::vec4 SizeAndReciprocal(uint32_t width, uint32_t height) {
			return {float(width), float(height), 1.0f / float(width), 1.0f / float(height)};
		}
	}

	bool ViewRecording::RecordNodeVelocity(const graph::RunContext &context) {
		if (!Prepared.Pipeline->Upscale.Velocity) return true;
		const auto depth = ReadPort(context, core::Name("depth"));
		if (Prepared.Temporal == nullptr || context.Writes.empty() || !depth.IsValid() ||
			!HoldsDepth(depth.Format))
			return false;
		const auto target = GraphTexture(context.Writes.front(), context, true);
		if (!target.IsValid()) return false;
		ENGINE_PROFILE_CAT("velocity", core::ProfileCategory::Render);
		TemporalView &view = *Prepared.Temporal;
		TemporalResources &temporal = *State->Temporal;
		if (!temporal.EnsureVelocity(target.Format)) return false;

		const Impl::SceneSlot &slot = State->SlotAt(State->ActiveSlot);
		// Which rows moved, before any pass opens, and which of those are drawn from
		// the level plan. Its slots are not resident ones, so their motion has a table
		// of its own.
		std::vector<uint8_t> moved(State->SlotMesh.size(), 0), leveled;
		const auto opaque = static_cast<uint32_t>(Prepared.OpaqueCount);
		const bool resides = Prepared.HaveInstances && State->ActiveInstanceWorld != nullptr;
		view.Motion.Begin(view.Ready, resides ? State->ActiveInstanceWorld->Instances.Generation() : 0);
		bool movedImpostors = false;
		if (resides) {
			ENGINE_PROFILE_CAT("velocity.find-moved", core::ProfileCategory::Render);
			const InstanceResidency &instances = State->ActiveInstanceWorld->Instances;
			// Whether the surface of the last row looked at puts vertices elsewhere.
			core::Name shader, shaderOwner;
			bool authored = false;
			const uint32_t end = static_cast<uint32_t>(
				std::min({size_t(Prepared.SceneCount) + opaque, moved.size(), slot.InstanceIndices.size()})
			);
			const uint32_t *const residents = slot.InstanceIndices.data();
			for (uint32_t draw = Prepared.SceneCount; draw < end; ++draw) {
				const uint32_t resident = residents[draw];
				const uint32_t writes = instances.WritesOf(resident);
				const uint32_t skin =
					resident < slot.SkinOffsets.size() ? slot.SkinOffsets[resident] : UINT32_MAX;
				if (skin == UINT32_MAX && !State->SlotShader[draw].IsValid() &&
					view.Motion.Rests(resident, writes))
					continue;
				// A carrier stands for bodies or points the device moves. Its own row says
				// nothing about where they were; the field's rows do.
				if (StandsForMany(*State, draw)) continue;
				const MeshEntry *const mesh = State->SlotMesh[draw];
				if (State->SlotShader[draw] != shader || State->SlotShaderOwner[draw] != shaderOwner) {
					shader = State->SlotShader[draw];
					shaderOwner = State->SlotShaderOwner[draw];
					const auto variant =
						State->ShaderVariants.find(Impl::ShaderVariantKey(shader, shaderOwner));
					authored = shader.IsValid() && variant != State->ShaderVariants.end() &&
							   variant->second.Velocity != nullptr;
				}
				const VertexValues values = authored ? State->VertexValuesOf(draw) : VertexValues{};
				moved[draw] = view.Motion.Visit(
					resident,
					instances.KeyOf(resident),
					instances.Row(resident),
					skin,
					mesh != nullptr ? mesh->JointCount : 0,
					slot.JointWords,
					authored ? &values : nullptr,
					writes
				);
				const LodDraw *const levels = moved[draw] != 0 ? State->LevelsAt(draw) : nullptr;
				if (levels == nullptr) continue;
				for (uint32_t level = 0; level < levels->LevelCount; ++level) {
					const LodDrawLevel &drawn = levels->Levels[level];
					view.Motion.Follow(
						drawn.Row,
						instances.Row(resident),
						State->LodFrame.Instances[drawn.Row],
						State->LodFrame.SkinOffsets[drawn.Row] != UINT32_MAX,
						drawn.Billboard
					);
				}
				leveled.resize(moved.size(), 0);
				std::swap(moved[draw], leveled[draw]);
			}
			// Parts that are impostors left the camera's list and may move as well.
			if (State->PartImpostorDraws != nullptr)
				for (const uint32_t resident : State->PartImpostorDraws->Alone()) {
					const uint32_t writes = instances.WritesOf(resident);
					if (view.Motion.Rests(resident, writes)) continue;
					movedImpostors = view.Motion.Visit(
										 resident,
										 instances.KeyOf(resident),
										 instances.Row(resident),
										 UINT32_MAX,
										 0,
										 slot.JointWords,
										 nullptr,
										 writes
									 ) ||
									 movedImpostors;
				}
		}
		ENGINE_DELTA_ROWS("render.motion.rows.find", opaque, view.Motion.Moved());
		view.Motion.End(slot.JointWords);
		SDL_GPUBuffer *const deformed =
			view.DeformedReady ? view.DeformedVertices : State->EnsureEmptyStorage();
		const bool drawable =
			deformed != nullptr && temporal.Rows != nullptr && temporal.PackedRows != nullptr;
		// Open before the rows go up, so that their copy counts to this pass.
		EnterNamedPass(context.Name);
		const bool rows = drawable && view.Motion.Moved() > 0 && temporal.UploadMotion(Live.Command, view);
		// The fields whose bodies moved since the picture the view keeps, and their
		// rows of then.
		std::vector<std::pair<BodyField *, SDL_GPUBuffer *>> fields;
		if (drawable && State->Bodies) {
			BodyField *last = nullptr;
			for (const BodyDevice::Carrier &carrier : State->Bodies->Carriers) {
				if (carrier.Field == std::exchange(last, carrier.Field)) continue;
				if (SDL_GPUBuffer *const then = carrier.Field->DrawRowsAt(view.Ready ? view.MotionFrame : 0))
					fields.emplace_back(carrier.Field, then);
			}
		}
		// The meshes of groups whose points moved, or whose surface moves them.
		struct MovedGroup {
			uint32_t Slot = 0;
			// How far from a point's row its row of then is.
			uint32_t Then = 0;
			const VertexValues *Read = nullptr;
		};
		std::vector<MovedGroup> groups;
		if (drawable && State->Groups && !State->Groups->Carriers.empty()) {
			const uint64_t frame = view.Ready ? view.MotionFrame : 0;
			for (uint32_t draw = Prepared.SceneCount; draw < Prepared.SceneCount + opaque; ++draw) {
				const GroupDevice::Carrier *const carrier = State->Groups->CarrierAt(draw);
				if (carrier == nullptr) continue;
				const uint32_t now = carrier->Field->FirstRow(), then = carrier->Field->RowsAt(frame);
				MovedGroup group{draw, then - now, nullptr};
				const core::Name shader = State->SlotShader[draw];
				const auto variant =
					State->ShaderVariants.find(Impl::ShaderVariantKey(shader, State->SlotShaderOwner[draw]));
				const bool authored = shader.IsValid() && variant != State->ShaderVariants.end() &&
									  variant->second.Velocity != nullptr;
				if (authored)
					group.Read = carrier->Field->ValuesAt(
						carrier->Kind, frame, State->VertexValuesOf(draw), State->FrameCounter
					);
				if (then != GroupRoom::NOWHERE && (authored || then != now)) groups.push_back(group);
			}
		}

		SDL_GPUColorTargetInfo colour{};
		colour.texture = target.Texture;
		colour.load_op = SDL_GPU_LOADOP_CLEAR;
		colour.store_op = SDL_GPU_STOREOP_STORE;
		colour.cycle = true;
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Live.Command, &colour, 1, nullptr);
		if (pass == nullptr) return false;
		const auto width = static_cast<float>(Prepared.SceneWidth);
		const auto height = static_cast<float>(Prepared.SceneHeight);
		const SDL_GPUViewport viewport{0.0f, 0.0f, width, height, 0.0f, 1.0f};
		const SDL_Rect scissor{
			0, 0, static_cast<int>(Prepared.SceneWidth), static_cast<int>(Prepared.SceneHeight)
		};
		SDL_SetGPUViewport(pass, &viewport);
		SDL_SetGPUScissor(pass, &scissor);
		State->Graphics.Bind(pass, temporal.CameraVelocity, PackTargetFormats(target.Format));
		const SDL_GPUTextureSamplerBinding binding{depth.Texture, State->Textures.PixelSampler()};
		SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
		const CameraVelocityUniforms camera{
			view.Reprojection(), {view.Jitter.x / width, view.Jitter.y / height, 0.0f, 0.0f}
		};
		SDL_PushGPUFragmentUniformData(Live.Command, 0, &camera, sizeof(camera));
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		Result.DrawCalls++;

		const bool swaying = State->Foliage != nullptr && State->Foliage->Draws(FoliageEye::Camera);
		const bool plants = swaying && view.Ready && view.Breeze.Clock.x >= 0.0f;
		if (rows || plants || !fields.empty() || !groups.empty()) {
			colour.load_op = SDL_GPU_LOADOP_LOAD;
			colour.cycle = false;
			SDL_GPUDepthStencilTargetInfo sceneDepth{};
			sceneDepth.texture = depth.Texture;
			sceneDepth.load_op = SDL_GPU_LOADOP_LOAD;
			sceneDepth.store_op = SDL_GPU_STOREOP_STORE;
			sceneDepth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
			sceneDepth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
			pass = SDL_BeginGPURenderPass(Live.Command, &colour, 1, &sceneDepth);
			if (pass == nullptr) return false;
			SDL_SetGPUViewport(pass, &viewport);
			SDL_SetGPUScissor(pass, &scissor);
			if (plants)
				Result.DrawCalls += State->Foliage->DrawMotion(
					*State,
					Live.Command,
					pass,
					{.Drawn = Prepared.Matrices.ViewProjection,
					 .Current = view.ViewProjection,
					 .Previous = view.PreviousViewProjection,
					 .Before = view.Breeze,
					 .Focal = 0.5f * height * Input.VisibilityViewer.Zoom},
					PackTargetFormats(target.Format, depth.Format)
				);
			if (rows || !fields.empty() || !groups.empty()) {
				MotionViews motion{
					Prepared.Matrices.ViewProjection, view.ViewProjection, view.PreviousViewProjection
				};
				State->BindPipeline(
					pass,
					temporal.Rows,
					Impl::PipelineFamily::Velocity,
					PackTargetFormats(target.Format, depth.Format)
				);
				State->BindInstanceBuffers(pass);
				const SDL_GPUBufferBinding indices{State->Meshes.Indices(), 0};
				SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
				const auto drawMoved =
					[&](std::span<const uint8_t> rowsOf,
						MotionTable table,
						SDL_GPUBuffer *was,
						uint32_t first,
						uint32_t count) {
						SDL_GPUBuffer *const before[] = {was, deformed};
						SDL_BindGPUVertexStorageBuffers(pass, 6, before, 2);
						motion.Table.x = static_cast<uint32_t>(table);
						SDL_PushGPUVertexUniformData(Live.Command, 0, &motion, sizeof(motion));
						State->SecondarySlotMask = rowsOf;
						Result.DrawCalls += State->DrawSlots(
							Live.Command,
							pass,
							first,
							count,
							nullptr,
							nullptr,
							nullptr,
							nullptr,
							nullptr,
							0,
							Result.Triangles,
							nullptr,
							Impl::SlotSelection::All,
							Impl::VisibilityPass::Secondary,
							Prepared.Pipeline->Name
						);
						State->SecondarySlotMask = {};
					};
				for (const auto &[field, then] : fields) {
					std::vector<uint8_t> bodies(moved.size(), 0);
					for (uint32_t draw = Prepared.SceneCount; draw < bodies.size(); ++draw) {
						const BodyDevice::Carrier *const carrier = State->Bodies->CarrierAt(draw);
						bodies[draw] = carrier != nullptr && carrier->Field == field;
					}
					drawMoved(bodies, MotionTable::Bodies, then, Prepared.SceneCount, opaque);
				}
				for (const MovedGroup &group : groups) {
					motion.Table.y = group.Read != nullptr ? 1u : 0u;
					motion.Table.z = group.Then;
					if (group.Read != nullptr) motion.Before = *group.Read;
					drawMoved({}, MotionTable::Bodies, State->Groups->Rows[0], group.Slot, 1);
				}
				motion.Table.y = motion.Table.z = 0;
				if (rows && !leveled.empty())
					drawMoved(leveled, MotionTable::LevelPlan, view.MotionRows, Prepared.SceneCount, opaque);
				if (rows)
					drawMoved(moved, MotionTable::Resident, view.MotionRows, Prepared.SceneCount, opaque);
				SDL_GPUBuffer *const before[] = {view.MotionRows, deformed};
				if (rows && movedImpostors)
					Result.DrawCalls += State->PartImpostorDraws->DrawMotion(
						*State,
						Live.Command,
						pass,
						Prepared.Matrices.ViewProjection,
						motion,
						before,
						PackTargetFormats(target.Format, depth.Format)
					);
			}
			SDL_EndGPURenderPass(pass);
		}
		view.Breeze = swaying ? State->Foliage->Breeze() : FoliageBreeze{.Clock = glm::vec4(-1.0f)};
		view.MotionFrame = State->FrameCounter;
		view.DeformedReady = false;
		if (view.Motion.DrewDeformed() && !temporal.KeepDeformed(Live.Command, view)) return false;
		StageHistoryWrites(context, Live.Command);
		return true;
	}

	bool ViewRecording::RecordUpscaleHints(
		const graph::RunContext &context, const Impl::NamedTexture &source, bool history
	) {
		const auto depth = ReadPort(context, core::Name("depth"));
		const auto velocity = ReadPort(context, core::Name("velocity"));
		const auto opaque = ReadPort(context, core::Name("opaque"));
		const auto mark = ReadPort(context, core::Name("mark"));
		const auto glass = Live.GlassTraced ? ReadPort(context, core::Name("glass")) : Impl::NamedTexture{};
		if (Prepared.Temporal == nullptr || !depth.IsValid() || !velocity.IsValid()) return false;
		TemporalView &view = *Prepared.Temporal;
		TemporalResources &temporal = *State->Temporal;
		const uint32_t width = Prepared.SceneWidth, height = Prepared.SceneHeight;
		const size_t now = view.Phase & 1, before = 1 - now;
		if (!temporal.EnsureUpscale()) return false;
		for (TemporalImage &surface : view.Surface)
			if (!temporal.Ensure(surface, width, height, SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT))
				return false;
		for (TemporalImage &hinted : view.Hints)
			if (!temporal.Ensure(hinted, width, height, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT))
				return false;

		SDL_GPUSampler *const nearest = State->Textures.PixelSampler();
		const glm::mat4 fromClip = PassUnclip::OfScene(Prepared.OutputMatrices.Projection).Matrix();
		// Both as the scene's depth is stored.
		const glm::vec2 depths = DepthUnder(
			glm::mat4(SceneDepth::Turned(view.PreviousProjection)),
			glm::mat4(SceneDepth::Turned(view.Projection))
		);
		const HintUniforms hints{
			view.Reprojection(),
			{fromClip[0][3], fromClip[1][3], fromClip[2][3], fromClip[3][3]},
			SizeAndReciprocal(width, height),
			{view.Jitter.x, view.Jitter.y, history ? 1.0f : 0.0f, opaque.IsValid() ? 1.0f : 0.0f},
			{mark.IsValid() ? 1.0f : 0.0f, depths.x, depths.y, glass.IsValid() ? 1.0f : 0.0f},
			{view.PreviousJitter.x, view.PreviousJitter.y, 0.0f, 0.0f}
		};
		{
			const std::array<SDL_GPUStorageTextureReadWriteBinding, 2> writes{
				SDL_GPUStorageTextureReadWriteBinding{view.Hints[now].Texture, 0, 0, true, 0, 0, 0},
				SDL_GPUStorageTextureReadWriteBinding{view.Surface[now].Texture, 0, 0, true, 0, 0, 0},
			};
			SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(Live.Command, writes.data(), 2, nullptr, 0);
			if (pass == nullptr) return false;
			SDL_BindGPUComputePipeline(pass, temporal.Hints);
			const std::array<SDL_GPUTextureSamplerBinding, 8> reads{
				SDL_GPUTextureSamplerBinding{source.Texture, nearest},
				SDL_GPUTextureSamplerBinding{opaque.IsValid() ? opaque.Texture : source.Texture, nearest},
				SDL_GPUTextureSamplerBinding{depth.Texture, nearest},
				SDL_GPUTextureSamplerBinding{velocity.Texture, nearest},
				SDL_GPUTextureSamplerBinding{
					history ? view.Surface[before].Texture : State->FallbackTexture, nearest
				},
				SDL_GPUTextureSamplerBinding{mark.IsValid() ? mark.Texture : State->FallbackTexture, nearest},
				SDL_GPUTextureSamplerBinding{
					glass.IsValid() ? glass.Texture : State->FallbackTexture, nearest
				},
				SDL_GPUTextureSamplerBinding{
					history ? view.Hints[before].Texture : State->FallbackTexture, nearest
				},
			};
			SDL_BindGPUComputeSamplers(pass, 0, reads.data(), static_cast<uint32_t>(reads.size()));
			SDL_PushGPUComputeUniformData(Live.Command, 0, &hints, sizeof(hints));
			SDL_DispatchGPUCompute(pass, (width + 7) / 8, (height + 7) / 8, 1);
			SDL_EndGPUComputePass(pass);
		}
		Result.ComputeDispatches++;
		return true;
	}

	bool ViewRecording::RecordTemporalUpscale(
		const graph::RunContext &context, const Impl::NamedTexture &source, SDL_GPUTexture *&result
	) {
		if (Prepared.Temporal == nullptr) return false;
		TemporalView &view = *Prepared.Temporal;
		TemporalResources &temporal = *State->Temporal;
		const uint32_t width = Prepared.SceneWidth, height = Prepared.SceneHeight;
		const bool history = view.Ready && view.KeptPhase + 1 == view.Phase;
		const size_t now = view.Phase & 1, before = 1 - now;
		for (size_t index = 0; index < 2; ++index)
			for (TemporalImage *const image : {&view.Colour[index], &view.Range[index]})
				if (!temporal.Ensure(
						*image,
						Prepared.UpscaledWidth,
						Prepared.UpscaledHeight,
						SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
					))
					return false;
		if (!RecordUpscaleHints(context, source, history)) return false;
		SDL_GPUSampler *const nearest = State->Textures.PixelSampler();
		{
			const std::array<SDL_GPUStorageTextureReadWriteBinding, 2> writes{
				SDL_GPUStorageTextureReadWriteBinding{view.Colour[now].Texture, 0, 0, true, 0, 0, 0},
				SDL_GPUStorageTextureReadWriteBinding{view.Range[now].Texture, 0, 0, true, 0, 0, 0},
			};
			SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(Live.Command, writes.data(), 2, nullptr, 0);
			if (pass == nullptr) return false;
			SDL_BindGPUComputePipeline(pass, temporal.Accumulate);
			const std::array<SDL_GPUTextureSamplerBinding, 4> reads{
				SDL_GPUTextureSamplerBinding{source.Texture, nearest},
				SDL_GPUTextureSamplerBinding{view.Hints[now].Texture, nearest},
				SDL_GPUTextureSamplerBinding{
					history ? view.Colour[before].Texture : State->FallbackTexture, Live.Sampler
				},
				SDL_GPUTextureSamplerBinding{
					history ? view.Range[before].Texture : State->FallbackTexture, Live.Sampler
				},
			};
			SDL_BindGPUComputeSamplers(pass, 0, reads.data(), static_cast<uint32_t>(reads.size()));
			const AccumulateUniforms uniforms{
				SizeAndReciprocal(width, height),
				SizeAndReciprocal(Prepared.UpscaledWidth, Prepared.UpscaledHeight),
				{view.Jitter.x, view.Jitter.y, history ? 1.0f : 0.0f, 0.0f}
			};
			SDL_PushGPUComputeUniformData(Live.Command, 0, &uniforms, sizeof(uniforms));
			SDL_DispatchGPUCompute(
				pass, (Prepared.UpscaledWidth + 7) / 8, (Prepared.UpscaledHeight + 7) / 8, 1
			);
			SDL_EndGPUComputePass(pass);
		}
		Result.ComputeDispatches++;
		view.KeptPhase = view.Phase;
		result = view.Colour[now].Texture;
		return true;
	}

	bool ViewRecording::RecordNodeUpscale(const graph::RunContext &context) {
		const graph::Node *const node = Prepared.Pipeline->Graph.Find(context.Node);
		const auto source = ReadPort(context, core::Name("source"));
		if (node == nullptr || context.Writes.empty() || !source.IsValid()) return false;
		const auto target = GraphTexture(context.Writes.front(), context, true);
		if (!target.IsValid()) return false;
		ENGINE_PROFILE_CAT("upscale", core::ProfileCategory::Render);
		if (!State->Temporal) State->Temporal = std::make_shared<TemporalResources>(*State);
		TemporalResources &temporal = *State->Temporal;
		if (!State->EnsureFullscreen(
				temporal.Sharpen, "upscale-sharpen.frag", 2, 1, std::array{target.Format}
			))
			return false;

		EnterNamedPass(context.Name);
		SDL_GPUSampler *const nearest = State->Textures.PixelSampler();
		SDL_GPUTexture *result = nullptr;
		const UpscaleMethod method = Prepared.Pipeline->Upscale.Method;
		if (method == UpscaleMethod::None) {
			result = source.Texture;
		} else if (method == UpscaleMethod::Fsr2) {
			if (!RecordFsr2(context, source, result)) return false;
		} else if (method == UpscaleMethod::Dlss && RecordDlss(context, source, result)) {
			// Drawn. A view it cannot draw takes the engine's own, which reads the same images.
		} else if (method == UpscaleMethod::Neural && RecordNeural(context, source, result)) {
			// Drawn, or as with DLSS.
		} else if (IsTemporal(method)) {
			if (!RecordTemporalUpscale(context, source, result)) return false;
		} else {
			constexpr SDL_GPUTextureFormat FORMAT = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			TemporalImage &enlarged = temporal.Enlarged;
			if (!State->EnsureFullscreen(temporal.Enlarge, "upscale-easu.frag", 1, 1, std::array{FORMAT}) ||
				!temporal.Ensure(
					enlarged,
					std::max(enlarged.Width, Prepared.UpscaledWidth),
					std::max(enlarged.Height, Prepared.UpscaledHeight),
					FORMAT,
					true
				))
				return false;
			const SDL_GPUTextureSamplerBinding binding{source.Texture, nearest};
			const glm::vec4 size{
				float(Prepared.SceneWidth),
				float(Prepared.SceneHeight),
				float(Prepared.UpscaledWidth),
				float(Prepared.UpscaledHeight)
			};
			Fullscreen(
				context.Name,
				temporal.Enlarge,
				Impl::NamedTexture{enlarged.Texture, Prepared.UpscaledWidth, Prepared.UpscaledHeight, FORMAT},
				std::span(&binding, 1),
				nullptr,
				nullptr,
				SDL_FColor{0, 0, 0, 0},
				&size,
				sizeof(size)
			);
			result = enlarged.Texture;
		}
		const std::array<SDL_GPUTextureSamplerBinding, 2> images{
			SDL_GPUTextureSamplerBinding{result, nearest},
			SDL_GPUTextureSamplerBinding{source.Texture, Live.Sampler},
		};
		const SharpenUniforms sharpen{
			{method == UpscaleMethod::None
				 ? 0.0f
				 : std::clamp(node->Number(core::Name("sharpness"), 0.2f), 0.0f, 1.0f),
			 float(Prepared.UpscaledWidth - 1),
			 float(Prepared.UpscaledHeight - 1),
			 0.0f},
			{float(Prepared.SceneWidth) / float(source.Width),
			 float(Prepared.SceneHeight) / float(source.Height),
			 0.0f,
			 0.0f}
		};
		// A picture built up to another size than the view's is finished at its own and then fitted.
		const bool fits = Prepared.UpscaledWidth != Prepared.OutputWidth ||
						  Prepared.UpscaledHeight != Prepared.OutputHeight;
		Impl::NamedTexture finished = target;
		if (fits) {
			TemporalImage &built = temporal.Built;
			if (!State->EnsureFullscreen(temporal.Fit, "upscale-fit.frag", 1, 1, std::array{target.Format}) ||
				!temporal.Ensure(
					built,
					std::max(built.Width, Prepared.UpscaledWidth),
					std::max(built.Height, Prepared.UpscaledHeight),
					target.Format,
					true,
					false
				))
				return false;
			temporal.BuiltFrame = State->FrameCounter;
			finished = {built.Texture, Prepared.UpscaledWidth, Prepared.UpscaledHeight, target.Format};
		}
		Fullscreen(
			context.Name,
			temporal.Sharpen,
			finished,
			images,
			nullptr,
			nullptr,
			SDL_FColor{0, 0, 0, 0},
			&sharpen,
			sizeof(sharpen)
		);
		if (fits) {
			const SDL_GPUTextureSamplerBinding built{finished.Texture, nearest};
			const glm::vec4 size{
				float(finished.Width), float(finished.Height), float(target.Width), float(target.Height)
			};
			Fullscreen(
				context.Name,
				temporal.Fit,
				target,
				std::span(&built, 1),
				nullptr,
				nullptr,
				SDL_FColor{0, 0, 0, 0},
				&size,
				sizeof(size)
			);
		}
		if (Prepared.Temporal != nullptr && !DrawLatePasses(context, target)) return false;
		StageHistoryWrites(context, Live.Command);
		return true;
	}
}
