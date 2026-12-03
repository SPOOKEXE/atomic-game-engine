// The sun's shadow map. In a large world the sun's map is the near cascade
// around the eye, and a second pass draws the whole-world far cascade into the
// shared shadow atlas; `graph::DirectionalShadowDomain` decides.

#include "capture/LocalShadowFaces.hpp"
#include "capture/ViewRecording.hpp"
#include "resources/Primitives.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Shadow.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>

#include <algorithm>

namespace engine::render {

	bool ViewRecording::RecordLocalLightShadow(const glm::mat4 &viewProjection) {
		if (!State->EnsureShadow() || State->ShadowTexture == nullptr) return false;
		return RecordCasterDepth(State->ShadowTexture, viewProjection);
	}

	void ViewRecording::EnsureLocalShadowAtlas() {
		if (LocalShadowAtlasRecorded) return;
		LocalShadowAtlasRecorded = true;
		const bool readers = ParticleCount > 0 || GraphEnabled(core::Name("fog"));
		if (!readers || !HaveInstances || SceneCount == 0) return;
		if (!RecordLocalShadowAtlas()) {
			ENGINE_ERROR("local shadow atlas could not be recorded");
			State->LocalShadows = LocalShadowUniforms{};
		}
	}

	bool ViewRecording::RecordLocalShadowAtlas() {
		State->LocalShadows = LocalShadowUniforms{};
		bool any = false;
		for (uint32_t row = 0; row < static_cast<uint32_t>(SceneLights.Count.x); ++row)
			any = any || SceneLightShadows[row];
		if (!any || !State->EnsureLocalShadowAtlas()) return true;
		bool first = true;
		for (uint32_t row = 0; row < static_cast<uint32_t>(SceneLights.Count.x); ++row) {
			if (!SceneLightShadows[row]) continue;
			const float tile = static_cast<float>(LOCAL_SHADOW_TILE);
			for (uint32_t face = 0; face < LocalShadowFaceCount(SceneLights, row); ++face) {
				const AtlasQuadrant region{float(face) * tile, float(row) * tile, tile, tile, {}};
				if (!RecordCasterDepth(
						State->LocalShadowAtlas,
						LocalShadowFace(SceneLights, row, face, SceneLightShadowNear[row]),
						&region,
						first
					))
					return false;
				first = false;
			}
			State->LocalShadows.Near[row] = glm::vec4{SceneLightShadowNear[row], 1.0f, 0.0f, 0.0f};
		}
		State->LocalShadows.Atlas = glm::vec4{
			1.0f,
			1.0f / float(LOCAL_SHADOW_TILE * 6),
			1.0f / float(LOCAL_SHADOW_TILE * MAX_SCENE_LIGHTS),
			0.0f
		};
		return true;
	}

	bool ViewRecording::RecordCasterDepth(
		SDL_GPUTexture *texture, const glm::mat4 &viewProjection, const AtlasQuadrant *region, bool clear
	) {
		SDL_GPUDepthStencilTargetInfo target{};
		target.texture = texture;
		target.clear_depth = 1.0f;
		// A clear ignores the viewport, so a region clears the whole atlas too.
		target.load_op = clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
		target.store_op = SDL_GPU_STOREOP_STORE;
		target.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
		target.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		target.cycle = region == nullptr;
		auto *pass = SDL_BeginGPURenderPass(Command, nullptr, 0, &target);
		if (pass == nullptr) return false;
		if (region != nullptr) {
			const SDL_GPUViewport viewport{region->X, region->Y, region->Width, region->Height, 0.0f, 1.0f};
			SDL_SetGPUViewport(pass, &viewport);
			const SDL_Rect scissor{
				static_cast<int>(region->X),
				static_cast<int>(region->Y),
				static_cast<int>(region->Width),
				static_cast<int>(region->Height)
			};
			SDL_SetGPUScissor(pass, &scissor);
		}
		// With no casters the pass is only a clear, and there may be no instance buffers.
		if (ReflectedCasters > 0 || SurfaceCasters > 0) {
			State->BindPipeline(pass, State->ShadowPipeline, Impl::PipelineFamily::Shadow);
			State->BindInstanceBuffers(pass);
			const SDL_GPUBufferBinding indices{State->Meshes.Indices(), 0};
			SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
			SDL_PushGPUVertexUniformData(Command, 0, &viewProjection, sizeof(viewProjection));
		}
		uint64_t triangles = 0;
		if (ReflectedCasters > 0)
			Result.DrawCalls += State->DrawSlots(
				Command, pass, 0, ReflectedCasters, nullptr, nullptr, nullptr, nullptr, nullptr, 0, triangles
			);
		if (SurfaceCasters > 0)
			Result.DrawCalls += State->DrawSlots(
				Command,
				pass,
				SceneReflected,
				SurfaceCasters,
				nullptr,
				nullptr,
				nullptr,
				nullptr,
				nullptr,
				0,
				triangles
			);
		SDL_EndGPURenderPass(pass);
		return true;
	}

	void ViewRecording::RegisterShadowNodes(ContextNodeTable<ViewRecording> &frameNodes) {
		frameNodes.Set(core::Name("shadow"), &ViewRecording::RecordNodeShadow);
	}

	bool ViewRecording::RecordNodeShadow(const graph::RunContext &context) {
		ViewRecording &recording = *this;
		Impl *const State = recording.State;
		FrameResult &result = recording.Result;
		SDL_GPUCommandBuffer *const command = recording.Command;
		const glm::mat4 &lightViewProjection = recording.LightViewProjection;
		const uint32_t sceneReflected = recording.SceneReflected;
		const uint32_t reflectedCasters = recording.ReflectedCasters;
		const uint32_t surfaceCasters = recording.SurfaceCasters;
		const bool haveShadow = recording.HaveShadow;
		const auto enterNamedPass = [&recording](
										core::Name name, SDL_GPUCommandBuffer *recordedCommand = nullptr
									) { recording.EnterNamedPass(name, recordedCommand); };
		enterNamedPass(context.Name);
		recording.EnsureLocalShadowAtlas();
		if (!haveShadow) {
			return recording.Request.Source->ImportedDirectionalShadow == 0;
		}
		const bool seeded = recording.Request.Source->ImportedDirectionalShadow != 0;
		if (seeded) {
			auto *source = State->FindPortalShadow(recording.Request.Source->ImportedDirectionalShadow);
			if (!source || !State->RecordPortalShadowImport(command, *source)) return false;
			ENGINE_PROFILE("portal shadow seed");
			if (source->Packed) {
				if (!State->PackedShadowPipeline) return false;
				SDL_GPUDepthStencilTargetInfo target{};
				target.texture = State->ShadowTexture;
				target.load_op = SDL_GPU_LOADOP_DONT_CARE;
				target.store_op = SDL_GPU_STOREOP_STORE;
				target.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
				target.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
				// Prepared nodes reuse this scratch in queue order until one final fence.
				target.cycle = State->PortalTreeJob.Prepared == 0;
				auto *decode = SDL_BeginGPURenderPass(command, nullptr, 0, &target);
				if (!decode) return false;
				State->BindPipeline(decode, State->PackedShadowPipeline, Impl::PipelineFamily::Other);
				SDL_BindGPUFragmentStorageBuffers(decode, 0, &source->Packed, 1);
				SDL_DrawGPUPrimitives(decode, 3, 1, 0, 0);
				SDL_EndGPURenderPass(decode);
				++result.DrawCalls;
				core::Metrics::Count("render.portal_shadow.packed_seed_bytes", source->GpuBytes);
			} else {
				auto *copy = SDL_BeginGPUCopyPass(command);
				if (!copy) return false;
				SDL_GPUTextureLocation from{}, to{};
				from.texture = source->Texture;
				to.texture = State->ShadowTexture;
				SDL_CopyGPUTextureToTexture(copy, &from, &to, SHADOW_RESOLUTION, SHADOW_RESOLUTION, 1, false);
				SDL_EndGPUCopyPass(copy);
			}
			core::Metrics::Count("render.portal_shadow.seed_bytes", PORTAL_SHADOW_BYTES);
			core::Metrics::Count("render.portal_shadow.seeds", 1);
		}

		{
			ENGINE_PROFILE_CAT("shadow pass", core::ProfileCategory::Render);

			SDL_GPUDepthStencilTargetInfo shadowTarget{};
			SDL_GPURenderPass *pass = nullptr;
			{
				ENGINE_PROFILE_CAT("shadow setup", core::ProfileCategory::Render);
				shadowTarget.texture = State->ShadowTexture;
				shadowTarget.clear_depth = 1.0f;
				shadowTarget.load_op = seeded ? SDL_GPU_LOADOP_LOAD : SDL_GPU_LOADOP_CLEAR;

				// **Stored, unlike the colour pass's depth.** This one is read by
				// the next pass, which is the entire point of rendering it.
				shadowTarget.store_op = SDL_GPU_STOREOP_STORE;
				shadowTarget.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
				shadowTarget.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
				shadowTarget.cycle = !seeded;

				pass = SDL_BeginGPURenderPass(command, nullptr, 0, &shadowTarget);
				if (!pass) return false;
				if (!seeded) core::Metrics::Count("render.shadow.clears", 1);
				// Empty source captures need a clear without nonexistent instance buffers.
				if (reflectedCasters > 0 || surfaceCasters > 0) {
					State->BindPipeline(pass, State->ShadowPipeline, Impl::PipelineFamily::Shadow);
					State->BindInstanceBuffers(pass);
					const SDL_GPUBufferBinding indexBinding{State->Meshes.Indices(), 0};
					SDL_BindGPUIndexBuffer(pass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
					SDL_PushGPUVertexUniformData(
						command, 0, &lightViewProjection, sizeof(lightViewProjection)
					);
				}
			}

			// **Only the opaque part of the scene casts**, and of that only what
			// `Visual::CastShadow` left switched on. A transparent pane writing
			// full depth into the shadow map would cast a solid shadow, which is
			// the most obviously wrong thing glass can do; an opaque thing that
			// should not occlude is the case the author decides, and it arrives
			// here as the caster runs `partition casters` produced.
			//
			// Two draws because the two runs are not adjacent - the surface
			// partition sits between them. The second is empty in every scene
			// with no mirror in it, which is almost all of them.
			// Depth only, with the colour sampler and compact fragment state that
			// let clipped surfaces cast their authored silhouette. The null
			// lighting pointer selects that path.
			uint64_t shadowTriangles = 0;
			{
				ENGINE_PROFILE_CAT("shadow draws", core::ProfileCategory::Render);
				if (reflectedCasters > 0) {
					result.DrawCalls += State->DrawSlots(
						command,
						pass,
						0,
						reflectedCasters,
						nullptr,
						nullptr,
						nullptr,
						nullptr,
						nullptr,
						0,
						shadowTriangles
					);
				}
				if (surfaceCasters > 0) {
					result.DrawCalls += State->DrawSlots(
						command,
						pass,
						sceneReflected,
						surfaceCasters,
						nullptr,
						nullptr,
						nullptr,
						nullptr,
						nullptr,
						0,
						shadowTriangles
					);
				}
			}

			{
				ENGINE_PROFILE_CAT("shadow end", core::ProfileCategory::Render);
				SDL_EndGPURenderPass(pass);
			}
		}

		// --- far sun cascade -------------------------------------------------
		//
		// In a large world the map above is the near cascade around the eye. The
		// whole-world far cascade goes into the cascade atlas, which every lit
		// pass already binds at `beamMap`, and the shaders read it past the near
		// map's edge.
		if (recording.SunCascade && State->EnsureBeams()) {
			ENGINE_PROFILE_CAT("sun far cascade", core::ProfileCategory::Render);
			const AtlasQuadrant region = SunCascadeQuadrant(SUN_CASCADE_RESOLUTION);
			if (!recording.RecordCasterDepth(State->BeamTexture, recording.FarLightViewProjection, &region))
				return false;
			State->Beams.SunFar = recording.FarLightViewProjection;
			State->Beams.SunFarRegion = region.Window;
			State->Beams.SunCascade = glm::vec4{
				1.0f, 1.0f / static_cast<float>(SUN_CASCADE_TILES * SUN_CASCADE_RESOLUTION), 0.0f, 0.0f
			};
		}

		return true;
	}
}
