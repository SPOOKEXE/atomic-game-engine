// The sun's shadow map. In a large world the sun's map is the near cascade
// around the eye, and a second pass draws the whole-world far cascade into the
// shared shadow atlas; `graph::DirectionalShadowDomain` decides.

#include "bodies/BodyField.hpp"
#include "capture/LocalShadowFaces.hpp"
#include "capture/ViewRecording.hpp"
#include "foliage/FoliageDevice.hpp"
#include "pipeline/RenderCounters.hpp"
#include "resources/Primitives.hpp"
#include "terrain/TerrainDevice.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/graph/Shadow.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>

#include <algorithm>

namespace engine::render {

	bool ViewRecording::RecordLocalLightShadow(const glm::mat4 &viewProjection, const glm::vec4 &housing) {
		if (!State->EnsureShadow(Prepared.Pipeline->Formats.Shadow)) return false;
		return RecordCasterDepth(
			State->ShadowTexture, State->ShadowFormat, viewProjection, nullptr, true, {}, housing
		);
	}

	// A failure leaves the lights without shadows rather than failing the frame.
	bool ViewRecording::RecordNodeLocalShadows(const graph::RunContext &context) {
		const bool sampled =
			Prepared.ParticleCount > 0 || (GraphEnabled(core::Name("fog")) && FogDraws()) ||
			(GraphEnabled(core::Name("weather-integrate")) &&
			 LocalLightsReachClouds(Prepared.SceneLights, Prepared.CurrentLighting.EnvironmentState));
		if (!sampled || !Prepared.HaveInstances || Prepared.SceneCount == 0) return true;
		ENGINE_PROFILE_CAT("local shadows", core::ProfileCategory::Render);
		if (!RecordLocalShadowAtlas(context.Name)) {
			ENGINE_ERROR("local shadow atlas could not be recorded");
			State->LocalShadows = LocalShadowUniforms{};
		}
		return true;
	}

	void ViewRecording::ReadLocalShadows(const graph::RunContext &context) {
		const auto *node = Prepared.Pipeline->Graph.Find(context.Node);
		const bool wired =
			node != nullptr &&
			std::find(node->ReadPorts.begin(), node->ReadPorts.end(), core::Name("local-shadows")) !=
				node->ReadPorts.end();
		State->LocalShadowReads = wired ? State->LocalShadows : LocalShadowUniforms{};
	}

	bool ViewRecording::RecordLocalShadowAtlas(core::Name node) {
		State->LocalShadows = LocalShadowUniforms{};
		bool any = false;
		for (uint32_t row = 0; row < static_cast<uint32_t>(Prepared.SceneLights.Count.x); ++row)
			any = any || Prepared.SceneLightShadows[row];
		if (!any) return true;
		if (!State->EnsureLocalShadowAtlas(Prepared.Pipeline->Formats.LocalShadows)) return false;
		EnterNamedPass(node);
		bool first = true;
		for (uint32_t row = 0; row < static_cast<uint32_t>(Prepared.SceneLights.Count.x); ++row) {
			if (!Prepared.SceneLightShadows[row]) continue;
			const float tile = static_cast<float>(LOCAL_SHADOW_TILE);
			for (uint32_t face = 0; face < LocalShadowFaceCount(Prepared.SceneLights, row); ++face) {
				const AtlasQuadrant region{float(face) * tile, float(row) * tile, tile, tile, {}};
				if (!RecordCasterDepth(
						State->LocalShadowAtlas.Texture,
						State->LocalShadowAtlas.Format,
						LocalShadowFace(Prepared.SceneLights, row, face, Prepared.SceneLightShadowNear[row]),
						&region,
						first,
						{},
						Prepared.SceneLightHousing[row]
					))
					return false;
				first = false;
			}
			State->LocalShadows.Near[row] = glm::vec4{Prepared.SceneLightShadowNear[row], 1.0f, 0.0f, 0.0f};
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
		SDL_GPUTexture *texture,
		SDL_GPUTextureFormat format,
		const glm::mat4 &viewProjection,
		const AtlasQuadrant *region,
		bool clear,
		const TargetPipeline &pipeline,
		const glm::vec4 &housing,
		bool casters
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
		auto *pass = SDL_BeginGPURenderPass(Live.Command, nullptr, 0, &target);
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
		casters = casters && (Prepared.ReflectedCasters > 0 || Prepared.SurfaceCasters > 0);
		if (casters) {
			const TargetPipeline &caster = pipeline != nullptr ? pipeline : State->ShadowPipeline;
			State->BindPipeline(pass, caster, Impl::PipelineFamily::Shadow, PackDepthFormat(format));
			State->BindInstanceBuffers(pass);
			const SDL_GPUBufferBinding indices{State->Meshes.Indices(), 0};
			SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
			const ShadowCasterUniforms uniforms{viewProjection, housing};
			SDL_PushGPUVertexUniformData(Live.Command, 0, &uniforms, sizeof(uniforms));
		}
		uint64_t triangles = 0;
		if (casters && Prepared.ReflectedCasters > 0)
			Result.DrawCalls += State->DrawSlots(
				Live.Command,
				pass,
				0,
				Prepared.ReflectedCasters,
				nullptr,
				nullptr,
				nullptr,
				nullptr,
				nullptr,
				0,
				triangles
			);
		if (casters && Prepared.SurfaceCasters > 0)
			Result.DrawCalls += State->DrawSlots(
				Live.Command,
				pass,
				Prepared.SceneReflected,
				Prepared.SurfaceCasters,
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
		frameNodes.Set(core::Name("local-shadows"), &ViewRecording::RecordNodeLocalShadows);
		// The rain map draws the same casters; the wetness update reads it.
		RegisterRainNodes(frameNodes);
	}

	bool ViewRecording::RecordNodeShadow(const graph::RunContext &context) {
		EnterNamedPass(context.Name);
		if (!Prepared.HaveShadow) {
			return true;
		}

		{
			ENGINE_PROFILE_CAT("shadow pass", core::ProfileCategory::Render);

			SDL_GPUDepthStencilTargetInfo shadowTarget{};
			SDL_GPURenderPass *pass = nullptr;
			{
				ENGINE_PROFILE_CAT("shadow setup", core::ProfileCategory::Render);
				shadowTarget.texture = State->ShadowTexture;
				shadowTarget.clear_depth = 1.0f;
				shadowTarget.load_op = SDL_GPU_LOADOP_CLEAR;

				// **Stored, unlike the colour pass's depth.** This one is read by
				// the next pass, which is the entire point of rendering it.
				shadowTarget.store_op = SDL_GPU_STOREOP_STORE;
				shadowTarget.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
				shadowTarget.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
				shadowTarget.cycle = true;

				pass = SDL_BeginGPURenderPass(Live.Command, nullptr, 0, &shadowTarget);
				if (!pass) return false;
				Count(RenderCounter::ShadowClears, 1);
				// Empty source captures need a clear without nonexistent instance buffers.
				if (Prepared.ReflectedCasters > 0 || Prepared.SurfaceCasters > 0) {
					State->BindPipeline(
						pass,
						State->ShadowPipeline,
						Impl::PipelineFamily::Shadow,
						PackDepthFormat(State->ShadowFormat)
					);
					State->BindInstanceBuffers(pass);
					const SDL_GPUBufferBinding indexBinding{State->Meshes.Indices(), 0};
					SDL_BindGPUIndexBuffer(pass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
					const ShadowCasterUniforms uniforms{Prepared.LightViewProjection};
					SDL_PushGPUVertexUniformData(Live.Command, 0, &uniforms, sizeof(uniforms));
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
			// Masks the caster slots the near sun cascade cannot see, or leaves every
			// slot drawn. That map covers only the eye's surroundings in a large
			// world, while the caster runs hold the whole world. Each slot is tested
			// as the sphere around its box, which needs no rotation, against the
			// side planes only: the shadow pipeline clamps depth instead of clipping
			// it, so a caster before the near plane or past the far one still
			// writes the map. A device body slot stands for bodies its row does not
			// bound, so it is kept. On StreamedTown the sphere test costs 0.05 ms a
			// frame where the rotated-box test cost 0.16 ms, more than it saved.
			const auto nearCascadeCasters = [&]() -> std::span<const uint8_t> {
				static thread_local std::vector<uint8_t> mask;
				if (!Prepared.SunCascade) return {};
				ENGINE_PROFILE_CAT("cull near cascade casters", core::ProfileCategory::Render);
				const uint32_t slots = Prepared.SceneReflected + Prepared.SurfaceCasters;
				if (slots > State->SceneOrder.size()) return {};
				const graph::Frustum frustum =
					graph::Frustum::FromViewProjection(Prepared.LightViewProjection);
				const graph::Plane *const sides = &frustum.Planes[graph::Frustum::Left];
				static_assert(graph::Frustum::Top == graph::Frustum::Left + 3);
				mask.assign(slots, 0u);
				for (uint32_t slot = 0; slot < slots; ++slot) {
					const uint32_t row = State->SceneOrder[slot];
					if (row >= State->SceneInstances.size()) return {};
					const scene::DrawInstance &instance = State->SceneInstances[row];
					const float radius = instance.HalfExtent.Magnitude();
					bool inside = true;
					for (uint32_t side = 0; side < 4 && inside; ++side)
						inside = sides[side].SignedDistance(instance.Frame.Position) >= -radius;
					mask[slot] = inside ? 1u : 0u;
				}
				if (State->Bodies != nullptr)
					for (uint32_t slot = 0; slot < slots; ++slot)
						if (State->Bodies->CarrierAt(slot) != nullptr) mask[slot] = 1u;
				return mask;
			};
			const std::span<const uint8_t> previousMask = State->SecondarySlotMask;
			State->SecondarySlotMask = nearCascadeCasters();
			{
				ENGINE_PROFILE_CAT("shadow draws", core::ProfileCategory::Render);
				if (Prepared.ReflectedCasters > 0) {
					Result.DrawCalls += State->DrawSlots(
						Live.Command,
						pass,
						0,
						Prepared.ReflectedCasters,
						nullptr,
						nullptr,
						nullptr,
						nullptr,
						nullptr,
						0,
						shadowTriangles
					);
				}
				if (Prepared.SurfaceCasters > 0) {
					Result.DrawCalls += State->DrawSlots(
						Live.Command,
						pass,
						Prepared.SceneReflected,
						Prepared.SurfaceCasters,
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

			State->SecondarySlotMask = previousMask;
			if (State->Foliage != nullptr)
				Result.DrawCalls += State->Foliage->Draw(
					*State,
					Live.Command,
					pass,
					FoliageEye::SunNear,
					Prepared.LightViewProjection,
					PackDepthFormat(State->ShadowFormat)
				);
			if (State->Terrain != nullptr)
				Result.DrawCalls += State->Terrain->Draw(
					*State,
					Live.Command,
					pass,
					TerrainEye::SunNear,
					Prepared.LightViewProjection,
					PackDepthFormat(State->ShadowFormat)
				);
			if (Prepared.ParticleCount > 0 && GraphEnabled(core::Name("particle-meshes")))
				State->DrawMeshParticles(
					Live.Command,
					pass,
					ParticleMeshLook::Shadow,
					Prepared.LightViewProjection,
					Input.VisibilityViewer,
					PackDepthFormat(State->ShadowFormat),
					Result
				);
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
		if (Prepared.SunCascade && State->EnsureBeams()) {
			ENGINE_PROFILE_CAT("sun far cascade", core::ProfileCategory::Render);
			const AtlasQuadrant region = SunCascadeQuadrant(SUN_CASCADE_RESOLUTION);
			if (!RecordCasterDepth(
					State->BeamTexture,
					State->DepthFormat,
					Prepared.FarLightViewProjection,
					&region,
					true,
					{},
					{},
					!Prepared.SunTraced
				))
				return false;
			if (!RecordFarOutdoorShadow(region)) return false;
			State->Beams.SunFar = Prepared.FarLightViewProjection;
			State->Beams.SunFarRegion = region.Window;
			State->Beams.SunCascade = glm::vec4{
				1.0f, 1.0f / static_cast<float>(SUN_CASCADE_TILES * SUN_CASCADE_RESOLUTION), 0.0f, 0.0f
			};
		}

		return true;
	}
}
