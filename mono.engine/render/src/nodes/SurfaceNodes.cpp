#include "EnvironmentModes.hpp"
#include "capture/ViewRecording.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "foliage/FoliageDevice.hpp"
#include "groups/InstanceGroups.hpp"
#include "impostor/PartImpostors.hpp"
#include "nodes/EyeTint.hpp"
#include "pipeline/RenderCounters.hpp"
#include "sky/PictureFrom.hpp"
#include "terrain/TerrainDevice.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Tagging.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <span>
#include <string>

namespace engine::render {
	namespace {
		// What a capture draws into: its own textures, or an atlas page.
		struct CaptureImages {
			RendererAccess::Impl::NamedTexture Colour;
			RendererAccess::Impl::NamedTexture Depth;
		};

		// What a capture draws of the scene's slots, found before any pass is open.
		struct CaptureWork {
			// Opaque panes that show no picture of their own and look the same but for their
			// places, or plain geometry in pane slots, which has the capture's own lighting.
			struct Panes {
				uint32_t First = 0;
				uint32_t Count = 0;
				float Effect = 0.0f;
				bool Plain = false;
				bool operator==(const Panes &) const = default;
			};
			// The world's own slots, then those of each group of `Groups`, each in slot order,
			// with their resident rows beside them.
			std::vector<uint32_t> Slots;
			std::vector<uint32_t> Rows;
			uint32_t World = 0;
			// Ranges of `Slots`.
			std::vector<Panes> Groups;
			// The slots of the opaque panes that show a capture of their own.
			std::vector<uint16_t> Nested;
			// Where its rows start among those of all captures.
			uint32_t FirstRow = 0;
			uint32_t Probes = 0;
		};

		// What `surface-capture` works in, kept for its memory. Workers read it through references,
		// since a name of a `thread_local` means their own.
		struct CaptureScratch {
			std::vector<uint8_t> Unseen;
			CaptureSlotBounds World, Panes;
			std::vector<uint16_t> PaneSlots, Drawn;
			std::vector<uint8_t> PanePlain;
			std::vector<CaptureWork> Works;
		};
	}

	void ViewRecording::RegisterSurfaceNodes(ContextNodeTable<ViewRecording> &nodes) {
		nodes.Set(core::Name("surface-capture"), &ViewRecording::RecordNodeSurfaceCapture);
	}

	void ViewRecording::DrawCaptureSky(
		SDL_GPURenderPass *pass,
		const Impl::NamedTexture &environment,
		const glm::mat4 &viewProjection,
		const core::Vector3 &eye,
		uint32_t width,
		uint32_t height
	) {
		// As the view does it: an image nothing wrote, or a black one without stars, leaves
		// the background it was cleared to.
		const bool planet = EnvironmentModesOf(Prepared.CurrentLighting.EnvironmentState).Planet;
		if (!environment.IsValid() || State->EnvironmentSignature(Live.Command, environment.Texture) == 0 ||
			(!State->Stars.Enabled && !State->Aurora.Enabled &&
			 State->IsBlackEnvironment(
				 Prepared.CurrentLighting.EnvironmentState, Live.Command, environment.Texture
			 )) ||
			!(planet ? State->EnsureCaptureTriangle(
						   State->CapturePlanetSkyPipeline,
						   "capture-sky.vert",
						   "capture-planet-sky.frag",
						   1,
						   true,
						   2
					   )
					 : State->EnsureCaptureSkyPipeline()))
			return;
		SkyUniforms sky = SkyUniformsOf(
			Prepared.Uniforms,
			PassUnclip::OfScene(viewProjection, glm::vec3{eye.X, eye.Y, eye.Z}),
			State->Stars,
			State->Aurora,
			State->AnimationSeconds
		);
		sky.Target = {float(width), float(height), 1.0f, 1.0f};
		State->Graphics.Bind(
			pass, planet ? State->CapturePlanetSkyPipeline : State->CaptureSkyPipeline, State->ActiveFormats
		);
		SDL_GPUTexture *const space = planet ? State->SpaceOf(environment.Texture) : environment.Texture;
		const SDL_GPUTextureSamplerBinding binding{
			space != nullptr ? space : State->FallbackTexture, Live.Sampler
		};
		if (planet) {
			PlaceRows place = State->Place;
			place.Head[9].w = space != nullptr ? 1.0f : 0.0f;
			SDL_PushGPUFragmentUniformData(Live.Command, 1, &place, sizeof(place));
		}
		SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
		SDL_PushGPUFragmentUniformData(Live.Command, 0, &sky, sizeof(sky));
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		++Result.DrawCalls;
		// What draws next binds its own pipeline and image again.
		State->ActivePipeline = {};
	}

	bool ViewRecording::RecordNodeSurfaceCapture(const graph::RunContext &context) {
		ENGINE_PROFILE_CAT("capture surfaces", core::ProfileCategory::Portals);
		EnterNamedPass(context.Name);
		ReadLocalShadows(context);
		auto &bank = *Prepared.Bank;
		if (Result.SurfaceBudgetExceeded) {
			return true;
		}
		State->RecordPortalImports(Live.Command, *Input.Source, Input.TargetSlot);
		if (!State->EnsureSurfaceSampler()) {
			return false;
		}
		const auto &captures = bank.CapturePlan;
		const Impl::NamedTexture environment = ReadPort(context, core::Name("environment"));
		bank.Sky = environment.Texture;
		uint64_t surfaceLookupProbes = 0;
		std::array<const SurfaceView *, scene::MAX_SURFACES> surfaceOf{};
		{
			ENGINE_PROFILE_CAT("index capture surfaces", core::ProfileCategory::Portals);
			for (const auto &surface : Input.Surfaces) {
				if (surface.Index >= 0 && size_t(surface.Index) < surfaceOf.size() &&
					surfaceOf[surface.Index] == nullptr) {
					surfaceOf[surface.Index] = &surface;
				}
			}
		}
		std::array<bool, scene::MAX_SURFACES> refresh{};
		std::array<uint64_t, scene::MAX_SURFACES> streams{};
		for (size_t index = 0; index < Prepared.AcceptedCount; ++index) {
			refresh[Prepared.Accepted[index].Index] = Prepared.Accepted[index].Refresh;
			streams[Prepared.Accepted[index].Index] = Prepared.Accepted[index].Streams;
		}
		// Whether a nested capture's pane covers no pixel centre of its parent's
		// image. Its picture would never be sampled, so it and its subtree are
		// not recorded and the parent draws the pane as a terminal one, which
		// shades no pixel either. A pane whose instances might draw outside
		// their boxes (a level of detail, an authored shader, a skin or a
		// deformed mesh) is kept.
		static thread_local CaptureScratch kept;
		CaptureScratch &scratch = kept;
		std::vector<uint8_t> &unseen = scratch.Unseen;
		unseen.assign(captures.Entries.size(), 0u);
		if (!(State->MeshDeform && State->MeshDeform->HasDeformed())) {
			ENGINE_PROFILE_CAT("find unseen captures", core::ProfileCategory::Portals);
			const auto reaches = [&](const SurfaceCaptureEntry &parent, int16_t slot) {
				const scene::SurfaceRun &run = Prepared.Plan.Runs[slot];
				for (const auto &[first, count] :
					 {std::pair{run.OpaqueFirst, run.OpaqueCount},
					  std::pair{run.BlendedFirst, run.BlendedCount}}) {
					for (uint32_t at = first; at < first + count; ++at) {
						if (at >= State->SceneOrder.size() || at >= State->SlotLod.size() ||
							at >= State->SlotShader.size() || State->SlotLod[at] != NO_LOD_DRAW ||
							State->SlotShader[at].IsValid() ||
							State->SceneOrder[at] >= State->SceneInstances.size()) {
							return true;
						}
						const scene::DrawInstance &instance = State->SceneInstances[State->SceneOrder[at]];
						if (instance.SkinCount != 0 || BoxReachesPixelCentre(
														   parent.Matrices.ViewProjection,
														   instance.Frame,
														   instance.HalfExtent,
														   parent.Width,
														   parent.Height
													   )) {
							return true;
						}
					}
				}
				return false;
			};
			// Entries are in discovery order, so a parent is decided before its children.
			for (size_t index = 0; index < captures.Entries.size(); ++index) {
				const SurfaceCaptureEntry &entry = captures.Entries[index];
				if (entry.Parent != NO_SURFACE_CAPTURE && entry.Slot >= 0 &&
					size_t(entry.Slot) < scene::MAX_SURFACES) {
					unseen[index] =
						unseen[entry.Parent] != 0u || !reaches(captures.Entries[entry.Parent], entry.Slot);
				}
			}
		}
		PrepareWaterPictures();
		// Whether a capture is drawn now and shows everything. A surface with a filter
		// keeps the meshes of its parts.
		const auto showsAll = [&](size_t index) {
			const SurfaceCaptureEntry &entry = captures.Entries[index];
			return refresh[entry.RootSlot] && unseen[index] == 0u &&
				   Input.Surfaces[entry.Source].TagFilter == 0;
		};
		{
			static thread_local std::vector<PartPictureLook> looks;
			looks.assign(captures.Entries.size(), {});
			for (size_t index = 0; index < looks.size(); ++index) {
				const SurfaceCaptureEntry &entry = captures.Entries[index];
				if (showsAll(index))
					looks[index] = PartPictureLookOf(
						entry.Matrices.ViewProjection,
						entry.Frame.Position,
						entry.Matrices.Projection[1][1],
						entry.Height
					);
			}
			PreparePartPictures(looks);
		}
		// Plants have no tags, so a surface that shows only some shows none of them.
		if (!Input.Source->Foliage.empty()) {
			static thread_local std::vector<FoliageLook> looks;
			looks.assign(captures.Entries.size(), {});
			for (size_t index = 0; index < looks.size(); ++index) {
				const SurfaceCaptureEntry &entry = captures.Entries[index];
				if (!showsAll(index)) continue;
				looks[index] = FoliagePictureLook(
					entry.Matrices.ViewProjection,
					entry.Frame.Position,
					entry.Matrices.Projection[1][1],
					entry.Height
				);
			}
			PrepareFoliagePictures(PictureOwner(core::Name("surfaces")), looks);
		}
		// Nor has the ground.
		if (Input.Source->Terrain != nullptr) {
			static thread_local std::vector<TerrainLook> looks;
			looks.assign(captures.Entries.size(), {});
			for (size_t index = 0; index < looks.size(); ++index) {
				const SurfaceCaptureEntry &entry = captures.Entries[index];
				looks[index] = TerrainPictureLook(
					entry.Matrices.ViewProjection,
					entry.Frame.Position,
					entry.Matrices.Projection[1][1],
					entry.Height
				);
				looks[index].Used = showsAll(index);
			}
			PrepareTerrainPictures(PictureOwner(core::Name("surfaces")), looks);
		}
		bool captureUploadedRibbons = false;
		const auto uploadRibbons = [&](std::span<const effects::RibbonVertex> vertices,
									   const effects::FaceImageStretch *faces) {
			if (vertices.empty()) {
				return true;
			}
			const uint32_t count = State->PrepareRibbons(vertices, faces);
			if (count != vertices.size()) {
				return false;
			}
			auto *copy = SDL_BeginGPUCopyPass(Live.Command);
			if (copy == nullptr) {
				return false;
			}
			Result.UploadedBytes += State->UploadRibbons(copy, "surface ribbon vertices");
			SDL_EndGPUCopyPass(copy);
			captureUploadedRibbons = true;
			return true;
		};
		// Where a capture's picture is: its root slot's texture or atlas cell,
		// or its level's mirror target.
		const auto imageOf = [&](uint16_t index) -> Impl::SurfaceImageView {
			const SurfaceCaptureEntry &entry = captures.Entries[index];
			if (entry.Depth == 1) {
				return State->SurfaceImage(bank, bank.Surfaces[entry.Slot]);
			}
			return {bank.Mirrors[Prepared.CaptureLevels - entry.Depth].Targets[entry.Slot].Colour};
		};
		// Every capture draws the world through its own narrow frustum, so the
		// world's slot boxes are bounded once and each capture skips the slots it
		// cannot see.
		CaptureSlotBounds &worldBounds = scratch.World;
		// The panes likewise: each one's rectangle bounded once, so a capture
		// tests blocks of panes instead of every pane in the world. A slot with
		// instances but no pane description this frame (a one-sided mirror
		// seen from behind, say) is bounded by its instances' boxes and drawn
		// as plain geometry.
		CaptureSlotBounds &paneBounds = scratch.Panes;
		std::vector<uint16_t> &paneSlots = scratch.PaneSlots;
		std::vector<uint8_t> &panePlain = scratch.PanePlain;
		paneBounds.Clear();
		paneSlots.clear();
		panePlain.clear();
		for (size_t slot = 0; slot < scene::MAX_SURFACES; ++slot) {
			if (Prepared.Plan.Runs[slot].OpaqueCount == 0) {
				continue;
			}
			const SurfaceView *surface = surfaceOf[slot];
			if (surface == nullptr) {
				const auto &run = Prepared.Plan.Runs[slot];
				core::AABB box;
				bool bounded = true;
				for (uint32_t at = run.OpaqueFirst; at < run.OpaqueFirst + run.OpaqueCount; ++at) {
					if (at >= State->SceneOrder.size() ||
						State->SceneOrder[at] >= State->SceneInstances.size()) {
						bounded = false;
						break;
					}
					const core::AABB part = graph::BoundsOf(State->SceneInstances[State->SceneOrder[at]]);
					box = at == run.OpaqueFirst ? part : box.Union(part);
				}
				if (!bounded) {
					// Unbounded: an infinite box that every frustum keeps.
					const float far = std::numeric_limits<float>::max();
					box = core::AABB({-far, -far, -far}, {far, far, far});
				}
				paneBounds.Add(box);
				paneSlots.push_back(uint16_t(slot));
				panePlain.push_back(1u);
				continue;
			}
			const auto centre = surface->PaneCentre;
			const auto first = surface->PaneFirst;
			const auto second = surface->PaneSecond;
			const core::Vector3 reach{
				std::abs(first.X) + std::abs(second.X),
				std::abs(first.Y) + std::abs(second.Y),
				std::abs(first.Z) + std::abs(second.Z),
			};
			paneBounds.Add(core::AABB(centre - reach, centre + reach));
			paneSlots.push_back(uint16_t(slot));
			panePlain.push_back(0u);
		}
		// Whether a pane's rectangle lies outside one plane, which `seesPane` finds by a whole clip.
		const auto rectangleOutside = [](const SurfaceView &pane, const graph::Frustum &frustum) {
			return std::ranges::any_of(frustum.Planes, [&](const graph::Plane &plane) {
				return plane.SignedDistance(pane.PaneCentre) + std::abs(plane.Normal.Dot(pane.PaneFirst)) +
						   std::abs(plane.Normal.Dot(pane.PaneSecond)) <
					   -1.0e-4f;
			});
		};
		// Whether every vertex of what a pane draws lies outside one plane of a capture's frustum,
		// where its meshes keep a CPU copy: nothing of it can reach a pixel, which the pane's
		// rectangle cannot show for a cell whose rectangle overhangs its shape. The planes go into
		// the space of the mesh and not its vertices into the world: few panes get this far.
		const auto outlineOutside = [&](const scene::SurfaceRun &run, const graph::Frustum &frustum) {
			constexpr size_t MAX_VERTICES = 64;
			const uint32_t end = run.OpaqueFirst + run.OpaqueCount;
			if (end > State->SlotMesh.size() || end > State->SceneOrder.size()) return false;
			size_t total = 0;
			for (uint32_t slot = run.OpaqueFirst; slot < end; ++slot) {
				const MeshEntry *mesh = State->SlotMesh[slot];
				if (mesh == nullptr || State->SceneOrder[slot] >= State->SceneInstances.size() ||
					(slot < State->SlotLod.size() && State->SlotLod[slot] != NO_LOD_DRAW) ||
					!(mesh->Extent.X > 1e-6f && mesh->Extent.Y > 1e-6f && mesh->Extent.Z > 1e-6f))
					return false;
				const size_t vertices = State->Meshes.HostVerticesOf(*mesh).size();
				total += vertices;
				if (vertices == 0 || total > MAX_VERTICES) return false;
			}
			return std::ranges::any_of(frustum.Planes, [&](const graph::Plane &plane) {
				constexpr float MARGIN = 1.0e-4f;
				for (uint32_t slot = run.OpaqueFirst; slot < end; ++slot) {
					const MeshEntry &mesh = *State->SlotMesh[slot];
					const auto &instance = State->SceneInstances[State->SceneOrder[slot]];
					// The model `ToGpu` builds: the mesh's box scaled to the
					// instance's box and centred on it.
					core::Vector3 normal = instance.Frame.VectorToObjectSpace(plane.Normal);
					normal.X *= instance.HalfExtent.X / mesh.Extent.X;
					normal.Y *= instance.HalfExtent.Y / mesh.Extent.Y;
					normal.Z *= instance.HalfExtent.Z / mesh.Extent.Z;
					const float distance =
						plane.SignedDistance(instance.Frame.Position) - normal.Dot(mesh.Centre);
					for (const auto &vertex : State->Meshes.HostVerticesOf(mesh)) {
						const auto &at = vertex.Position;
						if (normal.X * at[0] + normal.Y * at[1] + normal.Z * at[2] + distance >= -MARGIN)
							return false;
					}
				}
				return true;
			});
		};
		// A pane inside a capture shows its own capture, unless nothing of that can be seen.
		const auto childOf = [&](const SurfaceCaptureEntry &entry, size_t slot) {
			const uint16_t child = captures.ChildOf(entry, slot);
			return child != NO_SURFACE_CAPTURE && unseen[child] == 0u ? child : NO_SURFACE_CAPTURE;
		};
		// A bounding-sphere test first, which rejects most panes for a
		// fraction of the exact clip's cost.
		const auto seesPane =
			[](const SurfaceCaptureEntry &entry, const graph::Frustum &frustum, const SurfaceView &pane) {
				const float radius =
					std::sqrt(pane.PaneFirst.Dot(pane.PaneFirst) + pane.PaneSecond.Dot(pane.PaneSecond));
				return frustum.Intersects(pane.PaneCentre, radius) &&
					   graph::VisiblePane(
						   entry.Matrices.ViewProjection, pane.PaneCentre, pane.PaneFirst, pane.PaneSecond
					   );
			};
		// **Which slots each capture draws, for all of them at once and before a pass is open.** The
		// rows then go to the device in one copy, and slots left out between two that look alike
		// end no run: a capture of a room of alike parts is one draw and not one for each gap. Each
		// is found from the frame alone, so the workers share them.
		std::vector<CaptureWork> &works = scratch.Works;
		if (works.size() < captures.Entries.size()) works.resize(captures.Entries.size());
		const std::vector<uint32_t> &residents = State->SlotAt(State->ActiveSlot).InstanceIndices;
		const auto sceneSlots = uint32_t(std::min(State->SceneOrder.size(), residents.size()));
		const auto findWork = [&](size_t index, bool culled) {
			const SurfaceCaptureEntry &entry = captures.Entries[index];
			CaptureWork &work = works[index];
			work.Slots.clear();
			work.Groups.clear();
			work.Nested.clear();
			work.Probes = 0;
			const CaptureSight sight =
				CaptureSight::Of(entry.Matrices.ViewProjection, entry.Width, entry.Height);
			static thread_local std::vector<uint8_t> mask;
			if (culled)
				CullCaptureSlots(worldBounds, sight, mask);
			else
				mask.assign(Prepared.SceneReflected, 1u);
			HidePartPicture(index, mask);
			const auto reflected = std::min({uint32_t(mask.size()), Prepared.SceneReflected, sceneSlots});
			for (uint32_t slot = 0; slot < reflected; ++slot)
				if (mask[slot] != 0u) work.Slots.push_back(slot);
			work.World = uint32_t(work.Slots.size());

			const graph::Frustum &frustum = sight.Frustum;
			static thread_local std::vector<CaptureWork::Panes> panes;
			panes.clear();
			for (size_t block = 0; block < paneBounds.Blocks.size(); ++block) {
				if (!frustum.Intersects(paneBounds.Blocks[block])) continue;
				const size_t begin = block * CaptureSlotBounds::BLOCK;
				const size_t end = std::min(begin + CaptureSlotBounds::BLOCK, paneSlots.size());
				for (size_t at = begin; at < end; ++at) {
					const uint16_t slot = paneSlots[at];
					if (int16_t(slot) == entry.Arrival || !frustum.Intersects(paneBounds.Slots[at])) continue;
					const auto &run = Prepared.Plan.Runs[slot];
					if (panePlain[at] != 0u) {
						if (!outlineOutside(run, frustum))
							panes.push_back({run.OpaqueFirst, run.OpaqueCount, 0.0f, true});
						continue;
					}
					const SurfaceView &surface = *surfaceOf[slot];
					if (rectangleOutside(surface, frustum) || outlineOutside(run, frustum)) continue;
					++work.Probes;
					if (!seesPane(entry, frustum, surface)) continue;
					if (childOf(entry, slot) != NO_SURFACE_CAPTURE)
						work.Nested.push_back(slot);
					else
						panes.push_back({run.OpaqueFirst, run.OpaqueCount, float(surface.Effect)});
				}
			}
			std::ranges::sort(panes, [](const auto &left, const auto &right) {
				if (left.Plain != right.Plain) return left.Plain;
				return left.Effect != right.Effect ? left.Effect < right.Effect : left.First < right.First;
			});
			for (const CaptureWork::Panes &pane : panes) {
				if (work.Groups.empty() || work.Groups.back().Plain != pane.Plain ||
					work.Groups.back().Effect != pane.Effect)
					work.Groups.push_back({uint32_t(work.Slots.size()), 0, pane.Effect, pane.Plain});
				for (uint32_t slot = pane.First; slot < std::min(pane.First + pane.Count, sceneSlots); ++slot)
					work.Slots.push_back(slot);
				work.Groups.back().Count = uint32_t(work.Slots.size()) - work.Groups.back().First;
			}
			work.Rows.resize(work.Slots.size());
			for (size_t at = 0; at < work.Slots.size(); ++at)
				work.Rows[at] = residents[work.Slots[at]];
		};
		SDL_GPUBuffer *captureRows = nullptr;
		{
			std::vector<uint16_t> &drawn = scratch.Drawn;
			drawn.clear();
			for (const uint16_t index : captures.Postorder)
				if (refresh[captures.Entries[index].RootSlot] && unseen[index] == 0u) drawn.push_back(index);
			if (!drawn.empty()) {
				ENGINE_PROFILE_CAT("find what captures draw", core::ProfileCategory::Portals);
				const bool culled =
					worldBounds.Build(State->SceneInstances, State->SceneOrder, Prepared.SceneReflected);
				// A capture is some 5 us of work.
				parallel::Jobs::For(
					drawn.size(),
					8,
					[&](size_t begin, size_t end) {
						for (size_t at = begin; at < end; ++at)
							findWork(drawn[at], culled);
					},
					32
				);
				std::vector<uint32_t> &rows = State->GatheredRows;
				rows.clear();
				for (const uint16_t index : drawn) {
					works[index].FirstRow = uint32_t(rows.size());
					rows.insert(rows.end(), works[index].Rows.begin(), works[index].Rows.end());
					surfaceLookupProbes += works[index].Probes;
				}
				if (!rows.empty()) {
					captureRows = State->CaptureRows.Send(State->Device, Live.Command, rows);
					if (captureRows == nullptr) return false;
				}
			}
		}
		// Has the next draws take the slots `first` to `first + count` of a capture's work, until
		// `drawByScene`. What primes a pass meanwhile binds their rows.
		SlotPicks picks;
		picks.Indices = captureRows;
		picks.End = sceneSlots;
		picks.Eye = uint8_t(State->Groups ? State->Groups->SceneEye : GroupEye::All);
		const auto drawByWork = [&](const SurfaceCaptureEntry &entry, uint32_t first, uint32_t count) {
			const CaptureWork &work = works[size_t(&entry - captures.Entries.data())];
			picks.Slots = std::span(work.Slots).subspan(first, count);
			picks.First = work.FirstRow + first;
			State->SecondarySlotPicks = captureRows != nullptr ? &picks : nullptr;
		};
		const auto drawByScene = [&](SDL_GPURenderPass *pass) {
			if (std::exchange(State->SecondarySlotPicks, nullptr) != nullptr)
				State->BindInstanceBuffers(pass);
		};
		struct PicksEnd {
			Impl &State;
			~PicksEnd() {
				State.SecondarySlotPicks = nullptr;
			}
		} const picksEnd{*State};
		// Captures that see projected decals or the water of a round body leave their pass, to paint
		// the ones and to copy what lies under the other, and come back to it. So it has to keep its depth.
		const bool decals = ShowsDecals();
		const bool leaves = decals || (State->Place.Head[0].w > 0.0f && ShowsWaterPictures());
		// Everything one capture draws, into an open pass whose viewport is
		// already its rectangle. `cornerX`, `cornerY` is where that rectangle
		// starts in the target, for the shaders that read pixel positions, and
		// `ribbonFirst` where its faced ribbon vertices start in the buffer.
		// `target` is what the pass draws into; `pass` may be another on return.
		const auto drawCapture = [&](const SurfaceCaptureEntry &entry,
									 SDL_GPURenderPass *&pass,
									 const CaptureImages &target,
									 uint32_t cornerX = 0,
									 uint32_t cornerY = 0,
									 uint32_t ribbonFirst = 0) {
			if (!OrderCaptureTransparency(
					State->SceneInstances,
					State->SceneOrder,
					uint32_t(Prepared.SceneOpaque),
					Prepared.SceneTransparent,
					entry.Frame.Position,
					bank.CaptureBlendOrder
				)) {
				return false;
			}
			const PictureFrom from(*State, Prepared.CurrentLighting, entry.Frame.Position, Live.Command);
			const uint64_t filter = Input.Surfaces[entry.Source].TagFilter;
			const auto frame =
				FrameUniforms::OfScene(entry.Matrices.ViewProjection, Prepared.LightViewProjection);
			SDL_PushGPUVertexUniformData(Live.Command, 0, &frame, sizeof(frame));
			// The reflection of a far viewer is as far behind its picture.
			scene::Viewer seen = Input.VisibilityViewer;
			seen.Position = entry.Frame.Position;
			auto lighting = LightingAt(seen, 0, 1);
			lighting.Mirror.w = float(cornerX + cornerY * 4096);
			const CaptureSight sight =
				CaptureSight::Of(entry.Matrices.ViewProjection, entry.Width, entry.Height);
			const graph::Frustum &frustum = sight.Frustum;
			KeepSeen(State->SceneInstances, sight, bank.CaptureBlendOrder);
			const size_t place = size_t(&entry - captures.Entries.data());
			const CaptureWork &work = works[place];
			if (work.World > 0) DrawWorldInto(pass, lighting, filter);
			DrawTerrainPicture(pass, place, lighting, frame, entry.Matrices.ViewProjection);
			DrawFoliagePicture(pass, place, lighting, frame, entry.Matrices.ViewProjection);
			DrawPartPicture(pass, place, lighting, frame, entry.Matrices.ViewProjection);
			const auto shadow = ShadowBindings();
			// The picture of a pane in this capture, or of plain geometry in a pane's slot.
			// @param seen Whether the pane is known to be in view.
			const auto drawPane = [&](size_t slot, uint32_t firstSlot, uint32_t count, bool seen) {
				if (int16_t(slot) == entry.Arrival) {
					return;
				}
				if (count == 0) {
					return;
				}
				if (!seen) ++surfaceLookupProbes;
				const SurfaceView *surface = surfaceOf[slot];
				if (surface == nullptr) {
					SDL_PushGPUVertexUniformData(Live.Command, 0, &frame, sizeof(frame));
					Result.DrawCalls += State->DrawSlots(
						Live.Command,
						pass,
						firstSlot,
						count,
						&lighting,
						shadow.Texture,
						shadow.Sampler,
						nullptr,
						State->SurfaceSampler,
						filter,
						Result.Triangles,
						nullptr,
						Impl::SlotSelection::All,
						Impl::VisibilityPass::Secondary,
						Prepared.Pipeline->Name
					);
					return;
				}
				if (!seen && !seesPane(entry, frustum, *surface)) return;
				const uint16_t childIndex = childOf(entry, slot);
				auto paneLighting = lighting;
				auto paneFrame = frame;
				SDL_GPUTexture *texture = nullptr;
				// A terminal aperture fades to its world's ambient. No previous-frame
				// image is substituted for an unrequested camera.
				paneLighting.Flags.z = 3;
				if (childIndex != NO_SURFACE_CAPTURE) {
					const auto &child = captures.Entries[childIndex];
					const Impl::SurfaceImageView image = imageOf(childIndex);
					texture = image.Texture;
					paneLighting.SurfaceRect = image.Rect;
					paneLighting.Flags.z = 1;
					paneLighting.Flags.w = surface->ImageOpacity;
					paneFrame.SurfaceViewProjection = child.Matrices.ViewProjection;
				}
				paneLighting.Mirror.x = float(surface->Effect);
				paneLighting.Mirror.z = 0;
				SDL_PushGPUVertexUniformData(Live.Command, 0, &paneFrame, sizeof(paneFrame));
				Result.DrawCalls += State->DrawSlots(
					Live.Command,
					pass,
					firstSlot,
					count,
					&paneLighting,
					shadow.Texture,
					shadow.Sampler,
					texture,
					State->SurfaceSampler,
					filter,
					Result.Triangles,
					nullptr,
					Impl::SlotSelection::All,
					Impl::VisibilityPass::Secondary,
					Prepared.Pipeline->Name
				);
			};
			{
				ENGINE_PROFILE_CAT("compose capture opaque panes", core::ProfileCategory::Portals);
				if (!work.Nested.empty()) drawByScene(pass);
				for (const uint16_t slot : work.Nested) {
					const auto &run = Prepared.Plan.Runs[slot];
					drawPane(slot, run.OpaqueFirst, run.OpaqueCount, true);
				}
				// Terminal mirror panes share every uniform but their effect, and plain
				// geometry in pane slots shares the capture's own, so each set is one call.
				for (const CaptureWork::Panes &group : work.Groups) {
					auto paneLighting = lighting;
					if (!group.Plain) {
						paneLighting.Flags.z = 3;
						paneLighting.Mirror.x = group.Effect;
						paneLighting.Mirror.z = 0;
					}
					if (group.Count == 0) continue;
					const bool bound = State->SecondarySlotPicks != nullptr;
					drawByWork(entry, group.First, group.Count);
					if (!bound) State->BindInstanceBuffers(pass);
					SDL_PushGPUVertexUniformData(Live.Command, 0, &frame, sizeof(frame));
					const uint32_t first = picks.Slots.front();
					Result.DrawCalls += State->DrawSlots(
						Live.Command,
						pass,
						first,
						picks.Slots.back() + 1 - first,
						&paneLighting,
						shadow.Texture,
						shadow.Sampler,
						nullptr,
						State->SurfaceSampler,
						filter,
						Result.Triangles,
						nullptr,
						Impl::SlotSelection::All,
						Impl::VisibilityPass::Secondary,
						Prepared.Pipeline->Name
					);
				}
			}
			State->SecondarySlotPicks = nullptr;
			const ForwardPicture picture{
				.Rows =
					{.Depth = target.Depth,
					 .Area = {int(cornerX), int(cornerY), int(entry.Width), int(entry.Height)},
					 .ViewProjection = entry.Matrices.ViewProjection,
					 .TagFilter = filter,
					 .GroundLook = place},
				.Colour = target.Colour,
				.Viewer = seen
			};
			DrawPictureMeshParticles(picture, lighting, pass);
			if (decals && !PaintCaptureDecals(picture, lighting, pass)) {
				return false;
			}
			// Water has no tags either.
			if (filter == 0) {
				std::optional<PictureBefore> before;
				if (!KeepBeforeWater(picture, pass, before)) return false;
				DrawWaterPicture(
					pass,
					frame,
					entry.Matrices.ViewProjection,
					lighting,
					environment,
					entry.Height,
					place,
					before ? &*before : nullptr
				);
			}
			DrawCaptureSky(
				pass,
				environment,
				entry.Matrices.ViewProjection,
				entry.Frame.Position,
				entry.Width,
				entry.Height
			);
			// Each recursive capture owns its reflected eye and oblique pane clip.
			DrawGroundGrid(
				pass, entry.Matrices.ViewProjection, entry.Frame, WorldColourTarget::Hdr, State->ActiveFormats
			);
			const auto drawInterface = [&](bool onTop) {
				if (Prepared.DrawInterface) {
					Result.DrawCalls += Input.GameInterfaceHook->RecordWorld(
						WorldInterfaceCapture{
							Live.Command,
							pass,
							entry.Matrices.ViewProjection,
							entry.Frame,
							core::Color3{State->Ambient.x, State->Ambient.y, State->Ambient.z},
							core::Vector3{State->Sun.x, State->Sun.y, State->Sun.z},
							entry.Width,
							entry.Height,
							cornerX,
							cornerY,
							State->ActiveFormats
						},
						onTop,
						WorldColourTarget::Hdr
					);
				}
			};
			drawInterface(false);
			if (!bank.CaptureBlendOrder.empty()) {
				State->BindInstanceBuffers(pass);
				State->BindPipeline(
					pass,
					State->HdrTransparentPipeline,
					Impl::PipelineFamily::HdrTransparent,
					State->ActiveFormats
				);
			}
			for (size_t order = 0; order < bank.CaptureBlendOrder.size();) {
				const auto &draw = bank.CaptureBlendOrder[order];
				const int16_t surface = State->SceneInstances[draw.Source].Surface;
				uint32_t count = 1;
				// Adjacent slots with the same image binding retain ordinary draw batching.
				while (order + count < bank.CaptureBlendOrder.size()) {
					const auto &next = bank.CaptureBlendOrder[order + count];
					if (next.Slot != draw.Slot + count ||
						State->SceneInstances[next.Source].Surface != surface ||
						EyeTint::Colours(*State, next.Slot, next.Source)) {
						break;
					}
					++count;
				}
				if (surface >= 0 && size_t(surface) < scene::MAX_SURFACES) {
					drawPane(surface, draw.Slot, count, false);
				} else {
					if (scene::MatchesTags(State->SlotTags[draw.Slot], filter))
						TintBehind(pass, draw, entry.Matrices.ViewProjection, entry.Frame.Position);
					SDL_PushGPUVertexUniformData(Live.Command, 0, &frame, sizeof(frame));
					Result.DrawCalls += State->DrawSlots(
						Live.Command,
						pass,
						draw.Slot,
						count,
						&lighting,
						shadow.Texture,
						shadow.Sampler,
						nullptr,
						State->SurfaceSampler,
						filter,
						Result.Triangles,
						nullptr,
						Impl::SlotSelection::All,
						Impl::VisibilityPass::Secondary,
						Prepared.Pipeline->Name
					);
				}
				order += count;
			}
			if (Prepared.ParticleCount > 0) {
				Result.DrawCalls += State->DrawParticles(
					Live.Command,
					pass,
					entry.Matrices.ViewProjection,
					entry.Frame,
					seen,
					Result.Triangles,
					Result.ParticlesDrawn,
					Result.Culled,
					Prepared.SceneLights,
					WorldColourTarget::Hdr,
					TransparentLayerPhase::None,
					lighting.Mirror.w
				);
			}
			if (Prepared.RibbonCount > 0) {
				Result.DrawCalls += State->DrawRibbons(
					Live.Command,
					pass,
					entry.Matrices.ViewProjection,
					entry.Frame,
					seen,
					Input.RibbonRuns,
					Input.Source->RibbonFaces,
					Result.Triangles,
					WorldColourTarget::Hdr,
					TransparentLayerPhase::None,
					ribbonFirst,
					lighting.Mirror.w
				);
			}
			drawInterface(true);
			return true;
		};
		// What a finished capture records: its root slot's new picture.
		const auto finishCapture = [&](const SurfaceCaptureEntry &entry) {
			if (entry.Depth == 1) {
				Impl::SurfaceSlotState *const root = &bank.Surfaces[entry.Slot];
				root->ViewProjection = entry.Matrices.ViewProjection;
				root->Ready = true;
				root->Signature = Prepared.SurfaceSignature;
				root->Streams = streams[entry.Slot];
				root->RowsStale = false;
				root->Sky = State->EnvironmentSignature(Live.Command, environment.Texture);
				root->Drawn = Prepared.FrameSeconds;
			}
			++Result.SurfacePasses;
			const size_t level = std::min<size_t>(entry.Depth, Result.SurfacePassesByDepth.size()) - 1;
			++Result.SurfacePassesByDepth[level];
			Result.SurfacePixelsByDepth[level] += uint64_t(entry.Width) * entry.Height;
		};
		// While the frame is timed, the captures of each depth get a time of their
		// own once some are deeper than the view's: `surface-capture.depth-2`. The
		// first depth keeps the node's name.
		uint32_t timedDepth = 1;
		const auto timeDepth = [&](uint32_t depth) {
			if (!Live.NodeProfileActive || depth == timedDepth) return;
			timedDepth = depth;
			EnterNamedPass(
				depth == 1 ? context.Name
						   : core::Name(
								 std::string(context.Name.Text()) + std::string(CAPTURE_DEPTH_PASS) +
								 std::to_string(depth)
							 )
			);
		};
		const TargetFormats formats = PackTargetFormats(bank.Format, State->DepthFormat);
		// One capture inside an open atlas page pass, at `x`, `y` of the page.
		const auto captureInto = [&](const SurfaceCaptureEntry &entry,
									 SDL_GPURenderPass *&pass,
									 const CaptureImages &target,
									 uint32_t x,
									 uint32_t y,
									 uint32_t ribbonFirst) {
			const SDL_GPUViewport viewport{float(x), float(y), float(entry.Width), float(entry.Height), 0, 1};
			const SDL_Rect scissor{int(x), int(y), int(entry.Width), int(entry.Height)};
			SDL_SetGPUViewport(pass, &viewport);
			SDL_SetGPUScissor(pass, &scissor);
			drawByWork(entry, 0, works[size_t(&entry - captures.Entries.data())].World);
			PrimeScenePass(pass, Prepared.SceneLights, WorldColourTarget::Hdr, formats);
			if (!drawCapture(entry, pass, target, x, y, ribbonFirst)) {
				return false;
			}
			finishCapture(entry);
			return true;
		};
		// Opens a pass on a root atlas page. The page keeps its other cells'
		// pictures, so each cell about to be drawn is cleared on its own.
		const auto pageImages = [&](SDL_GPUTexture *page) {
			return CaptureImages{
				{page, CAPTURE_ATLAS_PAGE, CAPTURE_ATLAS_PAGE, bank.Format},
				{bank.AtlasDepth, CAPTURE_ATLAS_PAGE, CAPTURE_ATLAS_PAGE, State->DepthFormat}
			};
		};
		const auto openPage = [&](SDL_GPUTexture *page, std::span<const SDL_Rect> cleared) {
			auto *pass = OpenScenePass(
				page,
				bank.AtlasDepth,
				formats,
				false,
				nullptr,
				Prepared.SceneLights,
				nullptr,
				WorldColourTarget::Hdr,
				leaves,
				true
			);
			if (pass == nullptr) {
				return pass;
			}
			State->BindPipeline(
				pass, State->CaptureClearPipeline, Impl::PipelineFamily::Other, State->ActiveFormats
			);
			const glm::vec4 fog{State->FogColour.r, State->FogColour.g, State->FogColour.b, 1.0f};
			SDL_PushGPUFragmentUniformData(Live.Command, 0, &fog, sizeof(fog));
			for (const SDL_Rect &cell : cleared) {
				const SDL_GPUViewport viewport{
					float(cell.x), float(cell.y), float(cell.w), float(cell.h), 0, 1
				};
				SDL_SetGPUViewport(pass, &viewport);
				SDL_SetGPUScissor(pass, &cell);
				SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
			}
			return pass;
		};
		// One capture in a render pass of its own, into its slot's texture or
		// cell, or its level's mirror target. Children come before their parent
		// in `Postorder`, which is what lets one mirror target per level and
		// slot serve every parent in turn.
		const auto captureAlone = [&](const SurfaceCaptureEntry &entry) {
			timeDepth(entry.Depth);
			if (Prepared.RibbonCount > 0) {
				if (!effects::FaceRibbonVertices(
						Input.RibbonVertices, Input.RibbonRuns, entry.Frame.Position, bank.CaptureRibbons
					) ||
					!uploadRibbons(bank.CaptureRibbons, nullptr)) {
					return false;
				}
			}
			if (entry.Depth == 1 && bank.Surfaces[entry.Slot].Atlas) {
				const CaptureCells::Cell &cell = *bank.Surfaces[entry.Slot].Atlas;
				const SDL_Rect cleared{int(cell.X), int(cell.Y), int(entry.Width), int(entry.Height)};
				auto *pass = openPage(bank.RootPages[cell.Page], std::span(&cleared, 1));
				if (pass == nullptr) {
					return false;
				}
				const bool drawn =
					captureInto(entry, pass, pageImages(bank.RootPages[cell.Page]), cell.X, cell.Y, 0);
				if (pass != nullptr) SDL_EndGPURenderPass(pass);
				return drawn;
			}
			const uint32_t level = Prepared.CaptureLevels - entry.Depth;
			SDL_GPUTexture *colour = nullptr;
			SDL_GPUTexture *depth = nullptr;
			if (entry.Depth == 1) {
				const Impl::SurfaceSlotState &root = bank.Surfaces[entry.Slot];
				colour = root.Texture;
				depth = root.Depth;
			} else {
				const Impl::CaptureTarget *const mirror =
					State->EnsureMirror(Input.TargetSlot, level, entry.Slot, entry.Width, entry.Height);
				if (mirror == nullptr) {
					return false;
				}
				colour = mirror->Colour;
				depth = mirror->Depth;
			}
			const SDL_GPUViewport viewport{0, 0, float(entry.Width), float(entry.Height), 0, 1};
			drawByWork(entry, 0, works[size_t(&entry - captures.Entries.data())].World);
			auto *pass = OpenScenePass(
				colour,
				depth,
				formats,
				false,
				&viewport,
				Prepared.SceneLights,
				nullptr,
				WorldColourTarget::Hdr,
				true
			);
			if (pass == nullptr) {
				return false;
			}
			const bool drawn = drawCapture(
				entry,
				pass,
				{{colour, entry.Width, entry.Height, bank.Format},
				 {depth, entry.Width, entry.Height, State->DepthFormat}}
			);
			if (pass != nullptr) SDL_EndGPURenderPass(pass);
			if (!drawn || !RecordCaptureWeather(
							  context,
							  colour,
							  depth,
							  entry.Matrices.ViewProjection,
							  entry.Frame,
							  entry.Width,
							  entry.Height,
							  Prepared.CurrentLighting
						  ))
				return false;
			finishCapture(entry);
			return true;
		};
		// **Root cells, several captures to a pass.** A capture inside the
		// page rasterises a little differently from one at a texture's
		// origin, which deeper levels would compound through their parents,
		// so they keep mirror targets of their own and only roots take cells.
		// A deeper capture's mirror target is reused by the next root's
		// subtree, so a root with deeper captures is drawn right after them,
		// in `Postorder`; a root with none waits for the page pass its cell
		// shares with other such roots. Ribbons face each capture's eye, so a
		// page pass draws from one upload of every one of its captures' faced
		// copies, and a page whose copies would pass `RIBBON_BATCH_VERTICES`
		// takes several passes.
		static thread_local std::vector<uint16_t> rootOrder;
		static thread_local std::vector<SDL_Rect> cleared;
		std::array<bool, scene::MAX_SURFACES> parents{};
		rootOrder.clear();
		// The page's depth is as large as a shadow map, so a world without panes goes without it.
		const bool paged =
			Prepared.AtlasCaptures && std::ranges::any_of(captures.Postorder, [&](uint16_t index) {
				const auto &entry = captures.Entries[index];
				return entry.Depth == 1 && bank.Surfaces[entry.Slot].Atlas.has_value();
			});
		if (paged && !State->EnsureAtlasDepth(bank)) {
			return false;
		}
		for (const uint16_t index : captures.Postorder) {
			const auto &entry = captures.Entries[index];
			if (entry.Depth > 1) {
				parents[entry.RootSlot] = true;
			}
		}
		for (const uint16_t index : captures.Postorder) {
			const auto &entry = captures.Entries[index];
			if (!refresh[entry.RootSlot] || unseen[index] != 0u) {
				continue;
			}
			if (entry.Depth == 1 && bank.Surfaces[entry.Slot].Atlas && !parents[entry.RootSlot]) {
				rootOrder.push_back(index);
				continue;
			}
			if (!captureAlone(entry)) {
				return false;
			}
		}
		const auto pageOf = [&](uint16_t index) {
			return bank.Surfaces[captures.Entries[index].Slot].Atlas->Page;
		};
		std::stable_sort(rootOrder.begin(), rootOrder.end(), [&](uint16_t left, uint16_t right) {
			return pageOf(left) < pageOf(right);
		});
		constexpr size_t RIBBON_BATCH_VERTICES = size_t(1) << 18;
		const size_t ribbonVertices = Prepared.RibbonCount > 0 ? Input.RibbonVertices.size() : 0;
		const size_t batchLimit = ribbonVertices > 0
									  ? std::max<size_t>(1, RIBBON_BATCH_VERTICES / ribbonVertices)
									  : rootOrder.size();
		static thread_local std::vector<effects::RibbonVertex> batchRibbons;
		if (!rootOrder.empty()) timeDepth(1);
		for (size_t begin = 0; begin < rootOrder.size();) {
			const uint32_t page = pageOf(rootOrder[begin]);
			size_t end = begin;
			cleared.clear();
			batchRibbons.clear();
			while (end < rootOrder.size() && pageOf(rootOrder[end]) == page && end - begin < batchLimit) {
				const auto &entry = captures.Entries[rootOrder[end]];
				const CaptureCells::Cell &cell = *bank.Surfaces[entry.Slot].Atlas;
				cleared.push_back({int(cell.X), int(cell.Y), int(entry.Width), int(entry.Height)});
				if (ribbonVertices > 0) {
					if (!effects::FaceRibbonVertices(
							Input.RibbonVertices, Input.RibbonRuns, entry.Frame.Position, bank.CaptureRibbons
						)) {
						return false;
					}
					batchRibbons.insert(
						batchRibbons.end(), bank.CaptureRibbons.begin(), bank.CaptureRibbons.end()
					);
				}
				++end;
			}
			if (!uploadRibbons(batchRibbons, nullptr)) {
				return false;
			}
			auto *pass = openPage(bank.RootPages[page], cleared);
			if (pass == nullptr) {
				return false;
			}
			for (size_t at = begin; at < end; ++at) {
				const auto &entry = captures.Entries[rootOrder[at]];
				const CaptureCells::Cell &cell = *bank.Surfaces[entry.Slot].Atlas;
				const auto ribbonFirst = uint32_t((at - begin) * ribbonVertices);
				if (!captureInto(
						entry, pass, pageImages(bank.RootPages[page]), cell.X, cell.Y, ribbonFirst
					)) {
					if (pass != nullptr) SDL_EndGPURenderPass(pass);
					return false;
				}
			}
			SDL_EndGPURenderPass(pass);
			begin = end;
		}
		// Count actual lookup reads: the slot index replaces per-candidate scan comparisons.
		Count(RenderCounter::SurfaceLookupProbes, surfaceLookupProbes);
		for (size_t level = 0; level < Result.SurfacePassesByDepth.size(); ++level) {
			const auto from = [level](RenderCounter first) {
				return static_cast<RenderCounter>(static_cast<size_t>(first) + level);
			};
			Count(from(RenderCounter::SurfaceCapturesDepth1), Result.SurfacePassesByDepth[level]);
			Count(from(RenderCounter::SurfacePixelsDepth1), Result.SurfacePixelsByDepth[level]);
		}
		// The initial source upload remains valid when no capture replaced the shared buffer.
		if (captureUploadedRibbons && !uploadRibbons(Input.RibbonVertices, Input.Source->RibbonFaces)) {
			return false;
		}
		return true;
	}
}
