// The sun's shadow map. In a large world the sun's map is the near cascade
// around the eye, and a second pass draws the whole-world far cascade into the
// shared shadow atlas; `graph::DirectionalShadowDomain` decides.

#include "ContentHash.hpp"
#include "RendererTestHooks.hpp"
#include "SceneDepth.hpp"
#include "capture/LocalShadowFaces.hpp"
#include "capture/ViewRecording.hpp"
#include "foliage/FoliageDevice.hpp"
#include "nodes/LampCasters.hpp"
#include "nodes/SunCasters.hpp"
#include "nodes/SunTint.hpp"
#include "pipeline/RenderCounters.hpp"
#include "resources/Primitives.hpp"
#include "terrain/TerrainDevice.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Shadow.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>

#include <algorithm>
#include <array>
#include <memory>
#include <string>

namespace engine::render {

	LampCasters ViewRecording::CastersOf(const glm::vec4 &positionAndRange, uint32_t texels) const {
		return {
			*State,
			Prepared.ReflectedCasters,
			Prepared.SceneReflected,
			Prepared.SurfaceCasters,
			positionAndRange,
			texels
		};
	}

	bool ViewRecording::RecordLocalLightShadow(
		const glm::mat4 &viewProjection, const glm::vec4 &housing, LampCasters &casters
	) {
		if (!State->EnsureShadow(Prepared.Pipeline->Formats.Shadow)) return false;
		return RecordCasterDepth(
			State->ShadowTexture, State->ShadowFormat, viewProjection, nullptr, true, housing, true, &casters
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
			LampCasters casters = CastersOf(Prepared.SceneLights.Position[row], LOCAL_SHADOW_TILE);
			for (uint32_t face = 0; face < LocalShadowFaceCount(Prepared.SceneLights, row); ++face) {
				const AtlasQuadrant region{float(face) * tile, float(row) * tile, tile, tile, {}};
				if (!RecordCasterDepth(
						State->LocalShadowAtlas.Texture,
						State->LocalShadowAtlas.Format,
						LocalShadowFace(Prepared.SceneLights, row, face, Prepared.SceneLightShadowNear[row]),
						&region,
						first,
						Prepared.SceneLightHousing[row],
						true,
						&casters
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
		const glm::vec4 &housing,
		bool casters,
		LampCasters *lamp
	) {
		// With no casters the pass is only a clear, and there may be no instance buffers.
		casters = casters && (Prepared.ReflectedCasters > 0 || Prepared.SurfaceCasters > 0);
		std::span<const LampCasters::Range> seen;
		const bool lit = casters && lamp != nullptr;
		if (lit) {
			seen = lamp->In(viewProjection);
			if (State->Groups != nullptr && std::ranges::any_of(seen, [&](const LampCasters::Range &range) {
					return State->Groups->AnyIn(range.First, range.Count);
				})) {
				CullGroupsForLamp(*State, Live.Command, viewProjection);
				State->Groups->SceneEye = GroupEye::Lamp;
			}
		}
		SDL_GPUDepthStencilTargetInfo target{};
		target.texture = texture;
		target.clear_depth = OwnDepth::EMPTY;
		// A clear ignores the viewport, so a region clears the whole atlas too.
		target.load_op = clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
		target.store_op = SDL_GPU_STOREOP_STORE;
		target.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
		target.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		// The faces of lamps are drawn and read one after another, and would keep a map each.
		target.cycle = region == nullptr && lamp == nullptr && State->CyclesTargets();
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
		if (casters) {
			State->BindPipeline(
				pass, State->ShadowPipeline, Impl::PipelineFamily::Shadow, PackDepthFormat(format)
			);
			State->BindInstanceBuffers(pass);
			const SDL_GPUBufferBinding indices{State->Meshes.Indices(), 0};
			SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
			const auto uniforms = ShadowCasterUniforms::OfMap(viewProjection, housing);
			SDL_PushGPUVertexUniformData(Live.Command, 0, &uniforms, sizeof(uniforms));
		}
		uint64_t triangles = 0;
		const auto draw = [&](uint32_t first, uint32_t count) {
			Result.DrawCalls += State->DrawSlots(
				Live.Command, pass, first, count, nullptr, nullptr, nullptr, nullptr, nullptr, 0, triangles
			);
		};
		if (lit) {
			for (const LampCasters::Range &range : seen)
				draw(range.First, range.Count);
			if (State->Groups != nullptr) State->Groups->SceneEye = GroupEye::All;
		} else if (casters) {
			draw(0, Prepared.ReflectedCasters);
			draw(Prepared.SceneReflected, Prepared.SurfaceCasters);
		}
		SDL_EndGPURenderPass(pass);
		return true;
	}

	void ViewRecording::RegisterShadowNodes(ContextNodeTable<ViewRecording> &frameNodes) {
		frameNodes.Set(core::Name("shadow"), &ViewRecording::RecordNodeShadow);
		frameNodes.Set(core::Name("local-shadows"), &ViewRecording::RecordNodeLocalShadows);
		// The rain map draws the same casters; the wetness update reads it.
		RegisterRainNodes(frameNodes);
	}

	Renderer::Impl::SunMapsDrawn ViewRecording::SunMaps() const {
		return {
			Prepared.Pipeline,
			Input.World,
			Prepared.LightViewProjection,
			Prepared.SunMiddle ? Prepared.MiddleLightViewProjection : glm::mat4{1.0f},
			Prepared.SunCascade ? Prepared.FarLightViewProjection : glm::mat4{1.0f},
			Prepared.SunFine ? Prepared.FineLightViewProjection : glm::mat4{1.0f},
			Prepared.SunMiddle,
			Prepared.SunCascade,
			Prepared.SunFine,
			Prepared.SunTraced,
			Input.Source->EyeRig != 0 || !Input.Source->EyeHiddenRows.empty() ? Input.TargetSlot + 1 : 0,
		};
	}

	SDL_GPUTextureSamplerBinding ViewRecording::SunTintBinding() const {
		SDL_GPUTexture *image = State->ClearCasters != nullptr ? State->ClearCasters->Image() : nullptr;
		// Not the sampler of the shadow map, which a world that never had one lacks.
		return {image != nullptr ? image : State->FallbackTexture, State->SurfaceSampler};
	}

	bool ViewRecording::RecordNodeShadow(const graph::RunContext &context) {
		if (Prepared.Refuses(scene::RenderFeature::Shadows)) return true;
		EnterNamedPass(context.Name);
		if (!Prepared.HaveShadow) {
			return true;
		}
		State->BatchSun.reset();

		// In a large world no map draws every caster. The near one covers only the eye's
		// surroundings, and leaves out what its four sides do; the shadow pipeline clamps
		// depth instead of clipping it, so a caster before its near plane or past its far
		// one still writes it. The wide ones leave out what is smaller than a texel. If
		// the rows cannot be picked, every map draws every mesh.
		SunCasters *casters = nullptr;
		const uint32_t wide = !Prepared.SunCascade ? 0 : Prepared.SunOuter ? 3 : Prepared.SunMiddle ? 2 : 1;
		const bool atlas =
			(wide > 0 || Prepared.SunFine) && State->EnsureBeams(wide + uint32_t(Prepared.SunFine));
		const bool cascade = atlas && wide > 0;
		const AtlasQuadrant farRegion = SunCascadeQuadrant(SUN_CASCADE_RESOLUTION, 0, State->BeamMaps);
		if (Prepared.SunCascade) {
			if (State->SunPicks == nullptr) State->SunPicks = std::make_shared<SunCasters>();
			const auto texels = uint32_t(farRegion.Width);
			const float least = State->SunPicks->FarTexels;
			if (State->SunPicks->Record(
					*State,
					*Input.Source,
					Live.Command,
					{Prepared.ReflectedCasters, Prepared.SceneReflected, Prepared.SurfaceCasters},
					{{{Prepared.LightViewProjection, SHADOW_RESOLUTION, 0.0f},
					  {Prepared.MiddleLightViewProjection, Prepared.SunMiddle ? texels : 0, least},
					  {Prepared.OuterLightViewProjection,
					   Prepared.SunOuter ? texels : 0,
					   least,
					   Prepared.MiddleOfOuterViewProjection},
					  {Prepared.FarLightViewProjection, texels, least}}}
				))
				casters = State->SunPicks.get();
			if (casters != nullptr)
				CullGroupsForMap(
					*State, Live.Command, GroupEye::SunNear, Prepared.LightViewProjection, SHADOW_RESOLUTION
				);
		}

		{
			ENGINE_PROFILE_CAT("shadow pass", core::ProfileCategory::Render);

			SDL_GPUDepthStencilTargetInfo shadowTarget{};
			SDL_GPURenderPass *pass = nullptr;
			{
				ENGINE_PROFILE_CAT("shadow setup", core::ProfileCategory::Render);
				shadowTarget.texture = State->ShadowTexture;
				shadowTarget.clear_depth = OwnDepth::EMPTY;
				shadowTarget.load_op = SDL_GPU_LOADOP_CLEAR;

				// **Stored, unlike the colour pass's depth.** This one is read by
				// the next pass, which is the entire point of rendering it.
				shadowTarget.store_op = SDL_GPU_STOREOP_STORE;
				shadowTarget.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
				shadowTarget.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
				shadowTarget.cycle = State->CyclesTargets();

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
					if (casters != nullptr) State->SecondarySlotPicks = &casters->Picks(SunMap::Near);
					State->BindInstanceBuffers(pass);
					const SDL_GPUBufferBinding indexBinding{State->Meshes.Indices(), 0};
					SDL_BindGPUIndexBuffer(pass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
					const auto uniforms = ShadowCasterUniforms::OfMap(Prepared.LightViewProjection);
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

			State->SecondarySlotPicks = nullptr;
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

		// --- wide maps of the sun --------------------------------------------
		//
		// In a large world the map above is the near cascade around the eye. The far
		// one of the whole world goes into the cascade atlas, which every lit pass
		// already binds at `beamMap`, and the middle one beside it when the far one is
		// too coarse for a house. Where woods cast past that one and the far one is too
		// coarse for a tree, they have the outer one. The shaders read them past the near
		// map's edge.
		// They are kept while nothing in them changes.
		if (cascade) {
			if (!RecordWideSunMaps(context, casters)) return false;
			State->Beams.SunFar = Prepared.FarLightViewProjection;
			State->Beams.SunFarRegion = farRegion.Window;
			State->Beams.SunCascade = glm::vec4{1.0f, 1.0f / farRegion.Width, 0.0f, 0.0f};
			if (Prepared.SunMiddle) {
				State->Beams.SunMiddle = Prepared.MiddleLightViewProjection;
				State->Beams.SunMiddleRegion =
					SunCascadeQuadrant(SUN_CASCADE_RESOLUTION, 1, State->BeamMaps).Window;
				State->Beams.SunCascade.z = 1.0f;
			}
			if (Prepared.SunOuter) {
				State->Beams.SunOuter = Prepared.OuterLightViewProjection;
				State->Beams.SunOuterRegion =
					SunCascadeQuadrant(SUN_CASCADE_RESOLUTION, 2, State->BeamMaps).Window;
			}
		}
		if (atlas && Prepared.SunFine) {
			// Timed by itself, like the wide ones.
			EnterNamedPass(core::Name(std::string(context.Name.Text()) + ".fine"));
			if (RecordFineSunMap(wide)) {
				State->Beams.SunFine = Prepared.FineLightViewProjection;
				State->Beams.SunFineRegion =
					SunCascadeQuadrant(SUN_CASCADE_RESOLUTION, wide, State->BeamMaps).Window;
				State->Beams.SunCascade.y = 1.0f / farRegion.Width;
			}
		}
		// Rays find the colour of the sun behind clear things themselves, but the water of the
		// picture is lit by the maps in every kind of frame.
		if (Prepared.SceneTransparent > 0 && !test_support::SunTintOff.Armed() &&
			(!Prepared.SunTraced || WaterOf() != nullptr)) {
			if (State->ClearCasters == nullptr) State->ClearCasters = std::make_shared<SunTint>();
			if (State->ClearCasters->Record(
					*State,
					Live.Command,
					uint32_t(Prepared.SceneOpaque),
					Prepared.SceneTransparent,
					State->ShadowTexture,
					Prepared.LightViewProjection,
					Result.DrawCalls
				))
				State->Beams.SunCascade.w = 1.0f;
		}
		State->BatchSun = SunMaps();
		State->BatchSunBeams = State->Beams;

		return true;
	}

	bool ViewRecording::RecordFineSunMap(uint32_t place) {
		if (State->FineSunPicks == nullptr) State->FineSunPicks = std::make_shared<SunCasters>();
		const AtlasQuadrant region = SunCascadeQuadrant(SUN_CASCADE_RESOLUTION, place, State->BeamMaps);
		// Beside kept maps it wipes its own place, which holds none of them from now on.
		const bool alone = place == 0;
		if (alone)
			State->BeamContent = {};
		else if (!State->FineSunPicks->Wipes(*State) ||
				 !State->FineSunPicks->Wipe(
					 *State, Live.Command, State->BeamTexture, State->DepthFormat, region
				 ))
			return false;
		if (place < State->BeamContent.size()) State->BeamContent[place] = 0;
		FoliageLook seen;
		seen.Used = true;
		seen.Eye = Input.VisibilityViewer.Position;
		seen.Lens = Input.VisibilityViewer.DetailScale();
		seen.Away = Input.VisibilityViewer.Back;
		return RecordPlaceSunMap(
			State->BeamTexture, Prepared.FineLightViewProjection, seen, *State->FineSunPicks, &region, alone
		);
	}

	bool ViewRecording::RecordPlaceSunMap(
		SDL_GPUTexture *map,
		const glm::mat4 &light,
		const FoliageLook &seen,
		SunCasters &casters,
		const AtlasQuadrant *region,
		bool clear
	) {
		ENGINE_PROFILE_CAT("sun map of a place", core::ProfileCategory::Render);
		FoliageLook plants = seen;
		plants.ViewProjection = light;
		plants.Casts = true;
		plants.Ends = false;
		plants.Skip = 1;
		plants.Fades = false;
		const uint64_t whose =
			PictureOwner(core::Name("sun map of a place"), reinterpret_cast<uintptr_t>(&casters));
		PrepareFoliagePictures(whose, std::span(&plants, 1));
		const TerrainLook ground{true, light, false};
		PrepareTerrainPictures(whose, std::span(&ground, 1));

		// Only what falls in it, like the near map's own, or everything if it cannot be picked.
		SunCasters::Maps maps{};
		maps[size_t(SunMap::Near)] = {light, SHADOW_RESOLUTION, 0.0f};
		const bool picked = casters.Record(
			*State,
			*Input.Source,
			Live.Command,
			{Prepared.ReflectedCasters, Prepared.SceneReflected, Prepared.SurfaceCasters},
			maps
		);
		if (picked) {
			CullGroupsForMap(*State, Live.Command, GroupEye::SunNear, light, SHADOW_RESOLUTION);
			State->SecondarySlotPicks = &casters.Picks(SunMap::Near);
		}
		const SDL_GPUTextureFormat format = region != nullptr ? State->DepthFormat : State->ShadowFormat;
		const bool parts = RecordCasterDepth(map, format, light, region, clear);
		State->SecondarySlotPicks = nullptr;
		if (!parts) return false;

		SDL_GPUDepthStencilTargetInfo target{};
		target.texture = map;
		target.load_op = SDL_GPU_LOADOP_LOAD;
		target.store_op = SDL_GPU_STOREOP_STORE;
		target.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
		target.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(Live.Command, nullptr, 0, &target);
		if (pass == nullptr) return false;
		if (region != nullptr) {
			const SDL_GPUViewport viewport{region->X, region->Y, region->Width, region->Height, 0.0f, 1.0f};
			const SDL_Rect scissor{int(region->X), int(region->Y), int(region->Width), int(region->Height)};
			SDL_SetGPUViewport(pass, &viewport);
			SDL_SetGPUScissor(pass, &scissor);
		}
		const TargetFormats formats = PackDepthFormat(format);
		if (State->Foliage != nullptr)
			Result.DrawCalls += State->Foliage->DrawPictureDepth(*State, Live.Command, pass, 0, formats);
		if (State->Terrain != nullptr)
			Result.DrawCalls += State->Terrain->DrawPictureDepth(*State, Live.Command, pass, 0, formats);
		if (Prepared.ParticleCount > 0 && GraphEnabled(core::Name("particle-meshes"))) {
			scene::Viewer viewer = Input.VisibilityViewer;
			viewer.Position = seen.Eye;
			State->DrawMeshParticles(
				Live.Command, pass, ParticleMeshLook::Shadow, light, viewer, formats, Result
			);
		}
		SDL_EndGPURenderPass(pass);
		State->ActivePipeline = {};
		return true;
	}

	const glm::mat4 &ViewRecording::WideSunLight(SunMap map) const {
		return map == SunMap::Far	  ? Prepared.FarLightViewProjection
			   : map == SunMap::Outer ? Prepared.OuterLightViewProjection
									  : Prepared.MiddleLightViewProjection;
	}

	uint64_t ViewRecording::WideSunContent(SunMap map, const SunCasters *casters) const {
		ContentHash content;
		content.AddRow(WideSunLight(map));
		// Without rays for them the parts are in it too.
		const bool parts =
			!Prepared.SunTraced && (Prepared.ReflectedCasters > 0 || Prepared.SurfaceCasters > 0);
		if (parts) {
			const uint64_t cast = casters != nullptr ? casters->Content(map) : 0;
			if (cast == 0) return 0;
			content.Add(cast);
		}
		content.Add(parts ? 1 : 0)
			.Add(State->Foliage != nullptr ? State->Foliage->Content(WideSunPlants(map)) : 0)
			.Add(State->Terrain != nullptr ? State->Terrain->Content(WideSunGround(map)) : 0);
		return content.Value();
	}

	bool ViewRecording::RecordWideSunMaps(const graph::RunContext &context, SunCasters *casters) {
		// In the order of their places.
		constexpr std::array MAPS{SunMap::Far, SunMap::Middle, SunMap::Outer};
		constexpr std::array NAMES{".far", ".middle", ".outer"};
		const size_t count = Prepared.SunOuter ? 3 : Prepared.SunMiddle ? 2 : 1;
		std::array<uint64_t, MAPS.size()> wanted{};
		std::array<bool, MAPS.size()> owed{};
		for (size_t at = 0; at < count; ++at) {
			wanted[at] = WideSunContent(MAPS[at], casters);
			owed[at] = wanted[at] == 0 || State->BeamContent[at] != wanted[at];
		}
		const auto due = size_t(std::ranges::count(owed, true));
		if (due == 0) return true;
		// A clear takes them all, so one that is drawn beside a kept one wipes its own place.
		bool whole = due == count;
		if (!whole && !State->SunPicks->Wipes(*State)) {
			whole = true;
			owed.fill(true);
		}
		if (whole) State->BeamContent = {};
		for (size_t at = 0; at < count; ++at) {
			if (!owed[at]) continue;
			// Timed by themselves, since they cover far more than the near map.
			EnterNamedPass(core::Name(std::string(context.Name.Text()) + NAMES[at]));
			// Until it is whole it holds nothing.
			State->BeamContent[at] = 0;
			const AtlasQuadrant region =
				SunCascadeQuadrant(SUN_CASCADE_RESOLUTION, uint32_t(at), State->BeamMaps);
			if (!whole &&
				!State->SunPicks->Wipe(*State, Live.Command, State->BeamTexture, State->DepthFormat, region))
				return false;
			if (!RecordWideSunMap(MAPS[at], region, whole && at == 0, casters)) return false;
			State->BeamContent[at] = wanted[at];
		}
		return true;
	}

	bool ViewRecording::RecordWideSunMap(
		SunMap map, const AtlasQuadrant &region, bool clear, SunCasters *casters
	) {
		if (casters != nullptr) {
			if (!Prepared.SunTraced)
				CullGroupsForMap(
					*State,
					Live.Command,
					SunGroups(map),
					WideSunLight(map),
					uint32_t(region.Width),
					casters->Of(map).Least,
					casters->Of(map).Inside
				);
			State->SecondarySlotPicks = &casters->Picks(map);
		}
		const bool recorded = RecordCasterDepth(
			State->BeamTexture, State->DepthFormat, WideSunLight(map), &region, clear, {}, !Prepared.SunTraced
		);
		State->SecondarySlotPicks = nullptr;
		return recorded && RecordSimpleCasters(map, region, Prepared.SunTraced ? nullptr : casters);
	}
}
