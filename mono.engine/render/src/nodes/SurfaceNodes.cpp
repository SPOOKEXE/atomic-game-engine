#include "capture/ViewRecording.hpp"
#include "portal/PortalImageSampling.hpp"

#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/graph/Frustum.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace engine::render {

	void ViewRecording::RegisterSurfaceNodes(ContextNodeTable<ViewRecording> &nodes) {
		nodes.Set(core::Name("surface-capture"), &ViewRecording::RecordNodeSurfaceCapture);
	}

	bool ViewRecording::RecordNodeSurfaceCapture(const graph::RunContext &context) {
		ENGINE_PROFILE("capture mixed surfaces");
		EnterNamedPass(context.Name);
		auto &bank = *Bank;
		for (auto &light : bank.SeamLights) {
			light.Ready = false;
		}
		if (Result.SurfaceBudgetExceeded) {
			return true;
		}
		State->RecordPortalImports(Command, *Request.Source, Request.TargetSlot);
		if (!State->EnsureSurfaceSampler()) {
			return false;
		}
		const auto &captures = bank.CapturePlan;
		uint64_t surfaceLookupProbes = 0;
		std::array<const SurfaceView *, scene::MAX_SURFACES> surfaceOf{};
		{
			ENGINE_PROFILE_CAT("index capture surfaces", core::ProfileCategory::Render);
			for (const auto &surface : Request.Surfaces) {
				if (surface.Index >= 0 && size_t(surface.Index) < surfaceOf.size() &&
					surfaceOf[surface.Index] == nullptr) {
					surfaceOf[surface.Index] = &surface;
				}
			}
		}
		std::array<bool, scene::MAX_SURFACES> refresh{};
		for (const auto &portal : Request.Portals) {
			refresh[portal.Index] = true;
		}
		for (size_t index = 0; index < AcceptedCount; ++index) {
			refresh[Accepted[index].Index] = Accepted[index].Refresh;
		}
		bool captureUploadedRibbons = false;
		const auto uploadRibbons = [&](std::span<const effects::RibbonVertex> vertices) {
			if (vertices.empty()) {
				return true;
			}
			const uint32_t count = State->PrepareRibbons(vertices);
			if (count != vertices.size()) {
				return false;
			}
			auto *copy = SDL_BeginGPUCopyPass(Command);
			if (copy == nullptr) {
				return false;
			}
			const SDL_GPUTransferBufferLocation source{State->RibbonTransfer, 0};
			const SDL_GPUBufferRegion destination{
				State->RibbonBuffer, 0, count * uint32_t(sizeof(effects::RibbonVertex))
			};
			SDL_UploadToGPUBuffer(copy, &source, &destination, true);
			SDL_EndGPUCopyPass(copy);
			Result.UploadedBytes += destination.size;
			captureUploadedRibbons = true;
			return true;
		};
		const auto textureOf = [&](const SurfaceCaptureEntry &entry) -> SDL_GPUTexture * {
			const uint32_t level = PortalLevels - entry.Depth;
			if (entry.Kind == SurfaceCaptureKind::Portal) {
				return bank.Portals[level].Targets[entry.Slot].Colour;
			}
			if (entry.Depth == 1) {
				const auto &surface = bank.Surfaces[entry.Slot];
				return surface.Texture[surface.Slot];
			}
			return bank.Mirrors[level].Targets[entry.Slot].Colour;
		};
		// The fields come first: a capture pass projects them, so a lamp shining
		// into a hole lights the room a picture shows as it lights the eye's.
		auto &pictureViews = bank.SeamPictureViews;
		pictureViews.clear();
		for (const uint16_t index : captures.Postorder) {
			const auto &entry = captures.Entries[index];
			if (refresh[entry.RootSlot]) {
				pictureViews.push_back(entry.Matrices.ViewProjection);
			}
		}
		if (!CaptureSeamLights(WorldColourTarget::Hdr, pictureViews)) {
			return false;
		}
		// Every capture draws the world through its own narrow frustum, so the
		// world's slot boxes are bounded once here and each capture skips the
		// slots it cannot see.
		static thread_local CaptureSlotBounds worldBounds;
		static thread_local std::vector<uint8_t> worldMask;
		const bool cullWorld = worldBounds.Build(State->SceneInstances, State->SceneOrder, SceneReflected);
		// The panes likewise: each one's rectangle bounded once, so a capture
		// tests blocks of panes instead of every pane in the world. A slot with
		// instances but no pane description this frame (a one-sided mirror
		// seen from behind, say) is bounded by its instances' boxes and drawn
		// as plain geometry.
		static thread_local CaptureSlotBounds paneBounds;
		static thread_local std::vector<uint16_t> paneSlots;
		static thread_local std::vector<uint8_t> panePlain;
		// Each pane's drawn vertices in world space, where its meshes keep a CPU
		// copy. A capture skips a pane whose every vertex lies outside one of its
		// frustum planes: nothing of it can reach a pixel, which the pane's
		// rectangle cannot show for a cell whose rectangle overhangs its shape.
		static thread_local std::vector<core::Vector3> paneHull;
		static thread_local std::vector<std::pair<uint32_t, uint32_t>> paneHullRange;
		constexpr uint32_t UNBOUNDED_HULL = UINT32_MAX;
		constexpr uint32_t MAX_HULL_VERTICES = 64;
		paneBounds.Clear();
		paneSlots.clear();
		panePlain.clear();
		paneHull.clear();
		paneHullRange.clear();
		const auto hullOf = [&](const scene::SurfaceRun &run) -> std::pair<uint32_t, uint32_t> {
			const auto first = uint32_t(paneHull.size());
			for (uint32_t slot = run.OpaqueFirst; slot < run.OpaqueFirst + run.OpaqueCount; ++slot) {
				if (slot >= State->SlotMesh.size() || slot >= State->SceneOrder.size() ||
					State->SceneOrder[slot] >= State->SceneInstances.size() || State->SlotMesh[slot] == nullptr ||
					(slot < State->SlotLod.size() && State->SlotLod[slot] != NO_LOD_DRAW)) {
					return {first, UNBOUNDED_HULL};
				}
				const MeshEntry &mesh = *State->SlotMesh[slot];
				const auto vertices = State->Meshes.HostVerticesOf(mesh);
				const auto &instance = State->SceneInstances[State->SceneOrder[slot]];
				if (vertices.empty() || paneHull.size() - first + vertices.size() > MAX_HULL_VERTICES ||
					!(mesh.Extent.X > 1e-6f && mesh.Extent.Y > 1e-6f && mesh.Extent.Z > 1e-6f)) {
					return {first, UNBOUNDED_HULL};
				}
				// The model `ToGpu` builds: the mesh's box scaled to the
				// instance's box and centred on it.
				const core::Vector3 scale{
					instance.HalfExtent.X / mesh.Extent.X,
					instance.HalfExtent.Y / mesh.Extent.Y,
					instance.HalfExtent.Z / mesh.Extent.Z,
				};
				for (const auto &vertex : vertices) {
					const core::Vector3 local{
						(vertex.Position[0] - mesh.Centre.X) * scale.X,
						(vertex.Position[1] - mesh.Centre.Y) * scale.Y,
						(vertex.Position[2] - mesh.Centre.Z) * scale.Z,
					};
					paneHull.push_back(instance.Frame.PointToWorldSpace(local));
				}
			}
			return {first, uint32_t(paneHull.size()) - first};
		};
		for (size_t slot = 0; slot < scene::MAX_SURFACES; ++slot) {
			if (Plan.Runs[slot].OpaqueCount == 0) {
				continue;
			}
			const PortalView *portal = PortalOf[slot];
			const SurfaceView *surface = portal == nullptr ? surfaceOf[slot] : nullptr;
			if (portal == nullptr && surface == nullptr) {
				const auto &run = Plan.Runs[slot];
				core::AABB box;
				bool bounded = true;
				for (uint32_t at = run.OpaqueFirst; at < run.OpaqueFirst + run.OpaqueCount; ++at) {
					if (at >= State->SceneOrder.size() || State->SceneOrder[at] >= State->SceneInstances.size()) {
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
				paneHullRange.push_back(bounded ? hullOf(run) : std::pair{0u, UNBOUNDED_HULL});
				continue;
			}
			const auto centre = portal ? portal->Centre : surface->PaneCentre;
			const auto first = portal ? portal->First : surface->PaneFirst;
			const auto second = portal ? portal->Second : surface->PaneSecond;
			const core::Vector3 reach{
				std::abs(first.X) + std::abs(second.X),
				std::abs(first.Y) + std::abs(second.Y),
				std::abs(first.Z) + std::abs(second.Z),
			};
			paneBounds.Add(core::AABB(centre - reach, centre + reach));
			paneSlots.push_back(uint16_t(slot));
			panePlain.push_back(0u);
			paneHullRange.push_back(hullOf(Plan.Runs[slot]));
		}
		// Whether every hull vertex of the pane at `at` lies outside one plane.
		const auto hullOutside = [&](size_t at, const graph::Frustum &frustum) {
			const auto [first, count] = paneHullRange[at];
			if (count == UNBOUNDED_HULL || count == 0) {
				return false;
			}
			constexpr float MARGIN = 1.0e-4f;
			for (const graph::Plane &plane : frustum.Planes) {
				bool outside = true;
				for (uint32_t vertex = first; vertex < first + count && outside; ++vertex) {
					outside = plane.SignedDistance(paneHull[vertex]) < -MARGIN;
				}
				if (outside) {
					return true;
				}
			}
			return false;
		};
		// The atlas belongs to these passes only.
		struct SeamSpillScope {
			Impl *State;
			~SeamSpillScope() { State->SeamSpillTexture = nullptr; }
		} seamSpillScope{State};
		for (const uint16_t index : captures.Postorder) {
			const auto &entry = captures.Entries[index];
			if (!refresh[entry.RootSlot]) {
				continue;
			}
			const uint32_t level = PortalLevels - entry.Depth;
			SDL_GPUTexture *colour = nullptr;
			SDL_GPUTexture *depth = nullptr;
			Impl::SurfaceSlotState *root = nullptr;
			Impl::MirrorTarget *mirror = nullptr;
			uint32_t filter = 0;
			if (entry.Kind == SurfaceCaptureKind::Portal) {
				auto *target =
					State->EnsurePortal(Request.TargetSlot, level, entry.Slot, entry.Width, entry.Height);
				if (target == nullptr) {
					return false;
				}
				colour = target->Colour;
				depth = target->Depth;
				filter = Request.Portals[entry.Source].TagFilter;
			} else {
				filter = Request.Surfaces[entry.Source].TagFilter;
				if (entry.Depth == 1) {
					root = &bank.Surfaces[entry.Slot];
					colour = root->Texture[1u - root->Slot];
					depth = root->Depth;
				} else {
					mirror = State->EnsureMirror(
						Request.TargetSlot,
						level,
						entry.Slot,
						entry.Width,
						entry.Height,
						SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
					);
					if (mirror == nullptr) {
						return false;
					}
					colour = mirror->Colour;
					depth = mirror->Depth;
				}
			}
			std::span<const effects::RibbonRun> ribbonRuns = Request.RibbonRuns;
			if (RibbonCount > 0 && entry.Kind == SurfaceCaptureKind::Portal) {
				const PortalView &portal = Request.Portals[entry.Source];
				// Partner identifies a surface slot, while Portals is not slot-indexed.
				const auto partner = std::find_if(
					Request.Portals.begin(), Request.Portals.end(), [&](const PortalView &candidate) {
						return candidate.Index == portal.Partner;
					}
				);
				if (partner == Request.Portals.end()) return false;
				if (!effects::ProjectRibbonsThroughPortal(
						Request.RibbonVertices,
						Request.RibbonRuns,
						partner->Centre,
						// The far aperture's capture-facing half-space is opposite its outward
						// normal.
						partner->Normal * -1.0f,
						core::CFrame{},
						1.0f,
						bank.CaptureRibbonSource,
						bank.CaptureRibbonRuns
					)) {
					return false;
				}
				ribbonRuns = bank.CaptureRibbonRuns;
			}
			if (RibbonCount > 0) {
				if (!effects::FaceRibbonVertices(
						entry.Kind == SurfaceCaptureKind::Portal ? std::span(bank.CaptureRibbonSource)
																 : Request.RibbonVertices,
						ribbonRuns,
						entry.Frame.Position,
						bank.CaptureRibbons
					) ||
					!uploadRibbons(bank.CaptureRibbons)) {
					return false;
				}
			}
			if (!OrderCaptureTransparency(
					State->SceneInstances,
					State->SceneOrder,
					uint32_t(SceneOpaque),
					SceneTransparent,
					entry.Frame.Position,
					bank.CaptureBlendOrder
				)) {
				return false;
			}
			const SDL_GPUViewport viewport{0, 0, float(entry.Width), float(entry.Height), 0, 1};
			auto *pass = OpenScenePass(
				colour,
				depth,
				false,
				&viewport,
				SeamLightsFor(entry.Matrices.ViewProjection),
				nullptr,
				WorldColourTarget::Hdr,
				true
			);
			if (pass == nullptr) {
				return false;
			}
			const FrameUniforms frame{entry.Matrices.ViewProjection, LightViewProjection, glm::mat4{1}};
			SDL_PushGPUVertexUniformData(Command, 0, &frame, sizeof(frame));
			const auto lighting = LightingAt(entry.Frame.Position, 0, 1);
			const graph::Frustum frustum = graph::Frustum::FromViewProjection(entry.Matrices.ViewProjection);
			if (cullWorld) {
				CullCaptureSlots(worldBounds, frustum, worldMask);
				State->SecondarySlotMask = worldMask;
			}
			DrawWorldInto(pass, lighting, filter);
			State->SecondarySlotMask = {};
			const auto shadow = ShadowBindings();
			// Terminal mirror panes share every uniform but their effect, and plain
			// geometry in pane slots shares the capture's own, so the opaque
			// compose collects both and draws each set in one masked call rather
			// than one call per pane.
			struct TerminalPane {
				uint32_t First = 0;
				uint32_t Count = 0;
				float Effect = 0;
				// Plain geometry in a pane slot, drawn with the capture's lighting.
				bool Plain = false;
			};
			static thread_local std::vector<TerminalPane> terminalPanes;
			static thread_local std::vector<uint8_t> paneMask;
			terminalPanes.clear();
			const auto drawPane = [&](size_t slot, uint32_t firstSlot, uint32_t count, bool batch) {
				if (int16_t(slot) == entry.Arrival) {
					return;
				}
				if (count == 0) {
					return;
				}
				const PortalView *portal = PortalOf[slot];
				const SurfaceView *surface = nullptr;
				if (portal == nullptr) {
					++surfaceLookupProbes;
					surface = surfaceOf[slot];
				}
				if (portal == nullptr && surface == nullptr) {
					SDL_PushGPUVertexUniformData(Command, 0, &frame, sizeof(frame));
					Result.DrawCalls += State->DrawSlots(
						Command,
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
						Pipeline->Name
					);
					return;
				}
				const auto centre = portal ? portal->Centre : surface->PaneCentre;
				const auto first = portal ? portal->First : surface->PaneFirst;
				const auto second = portal ? portal->Second : surface->PaneSecond;
				// A bounding-sphere test first, which rejects most panes for a
				// fraction of the exact clip's cost.
				const float radius = std::sqrt(first.Dot(first) + second.Dot(second));
				if (!frustum.Intersects(centre, radius) ||
					!graph::VisiblePane(entry.Matrices.ViewProjection, centre, first, second)) {
					return;
				}
				const uint16_t childIndex = entry.Children[slot];
				if (batch && portal == nullptr && childIndex == NO_SURFACE_CAPTURE) {
					terminalPanes.push_back({firstSlot, count, float(surface->Effect)});
					return;
				}
				auto paneLighting = lighting;
				auto paneFrame = frame;
				SDL_GPUTexture *texture = nullptr;
				// A terminal aperture fades to its world's ambient. No previous-frame
				// image is substituted for an unrequested camera.
				paneLighting.Flags.z = 3;
				if (childIndex != NO_SURFACE_CAPTURE) {
					const auto &child = captures.Entries[childIndex];
					texture = textureOf(child);
					paneLighting.Flags.z = portal ? 2 : 1;
					paneLighting.Flags.w = surface ? surface->ImageOpacity : 1;
					paneFrame.SurfaceViewProjection = child.Matrices.ViewProjection;
				}
				if (portal) {
					paneLighting.PaneNormal = {portal->Normal.X, portal->Normal.Y, portal->Normal.Z, 0};
					if (portal->ExternalImage) {
						const auto *imported =
							State->FindPortalImport(*Request.Source, Request.TargetSlot, *portal, Command);
						if (imported) {
							texture = imported->Texture;
							paneLighting.Flags.z = 4;
							paneFrame.SurfaceViewProjection = PortalImageSampling(
								imported->Binding.Sampling,
								entry.Frame.Position,
								portal->Centre,
								portal->Normal
							);
						}
					}
				} else {
					paneLighting.Mirror.x = float(surface->Effect);
				}
				paneLighting.Mirror.z = 0;
				SDL_PushGPUVertexUniformData(Command, 0, &paneFrame, sizeof(paneFrame));
				Result.DrawCalls += State->DrawSlots(
					Command,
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
					Pipeline->Name
				);
			};
			{
				ENGINE_PROFILE_CAT("compose capture opaque panes", core::ProfileCategory::Render);
				for (size_t block = 0; block < paneBounds.Blocks.size(); ++block) {
					if (!frustum.Intersects(paneBounds.Blocks[block])) {
						continue;
					}
					const size_t begin = block * CaptureSlotBounds::BLOCK;
					const size_t end = std::min(begin + CaptureSlotBounds::BLOCK, paneSlots.size());
					for (size_t at = begin; at < end; ++at) {
						if (frustum.Intersects(paneBounds.Slots[at]) && !hullOutside(at, frustum)) {
							const uint16_t slot = paneSlots[at];
							const auto &run = Plan.Runs[slot];
							if (panePlain[at] != 0u) {
								if (int16_t(slot) != entry.Arrival) {
									terminalPanes.push_back({run.OpaqueFirst, run.OpaqueCount, 0.0f, true});
								}
							} else {
								drawPane(slot, run.OpaqueFirst, run.OpaqueCount, true);
							}
						}
					}
				}
				std::sort(terminalPanes.begin(), terminalPanes.end(), [](const auto &left, const auto &right) {
					if (left.Plain != right.Plain) return left.Plain;
					return left.Effect != right.Effect ? left.Effect < right.Effect : left.First < right.First;
				});
				for (size_t begin = 0; begin < terminalPanes.size();) {
					size_t end = begin;
					uint32_t last = 0;
					while (end < terminalPanes.size() && terminalPanes[end].Plain == terminalPanes[begin].Plain &&
						   terminalPanes[end].Effect == terminalPanes[begin].Effect) {
						last = std::max(last, terminalPanes[end].First + terminalPanes[end].Count);
						++end;
					}
					if (paneMask.size() < last) {
						paneMask.resize(last, 0u);
					}
					for (size_t at = begin; at < end; ++at) {
						std::fill_n(paneMask.begin() + terminalPanes[at].First, terminalPanes[at].Count, uint8_t{1});
					}
					auto paneLighting = lighting;
					if (!terminalPanes[begin].Plain) {
						paneLighting.Flags.z = 3;
						paneLighting.Mirror.x = terminalPanes[begin].Effect;
						paneLighting.Mirror.z = 0;
					}
					SDL_PushGPUVertexUniformData(Command, 0, &frame, sizeof(frame));
					State->SecondarySlotMask = paneMask;
					const uint32_t first = terminalPanes[begin].First;
					Result.DrawCalls += State->DrawSlots(
						Command,
						pass,
						first,
						last - first,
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
						Pipeline->Name
					);
					State->SecondarySlotMask = {};
					for (size_t at = begin; at < end; ++at) {
						std::fill_n(paneMask.begin() + terminalPanes[at].First, terminalPanes[at].Count, uint8_t{0});
					}
					begin = end;
				}
			}
			// Each recursive capture owns its transformed eye and oblique aperture clip.
			DrawGroundGrid(pass, entry.Matrices.ViewProjection, entry.Frame, WorldColourTarget::Hdr);
			const auto drawInterface = [&](bool onTop) {
				if (DrawInterface) {
					Result.DrawCalls += Request.GameInterfaceHook->RecordWorld(
						Command,
						pass,
						entry.Matrices.ViewProjection,
						entry.Frame,
						core::Color3{State->Ambient.x, State->Ambient.y, State->Ambient.z},
						core::Vector3{State->Sun.x, State->Sun.y, State->Sun.z},
						entry.Width,
						entry.Height,
						onTop,
						WorldColourTarget::Hdr
					);
				}
			};
			drawInterface(false);
			if (!bank.CaptureBlendOrder.empty()) {
				State->BindPipeline(
					pass, State->HdrTransparentPipeline, Impl::PipelineFamily::HdrTransparent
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
						State->SceneInstances[next.Source].Surface != surface) {
						break;
					}
					++count;
				}
				if (surface >= 0 && size_t(surface) < scene::MAX_SURFACES) {
					drawPane(surface, draw.Slot, count, false);
				} else {
					SDL_PushGPUVertexUniformData(Command, 0, &frame, sizeof(frame));
					Result.DrawCalls += State->DrawSlots(
						Command,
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
						Pipeline->Name
					);
				}
				order += count;
			}
			if (ParticleCount > 0) {
				Result.DrawCalls += State->DrawParticles(
					Command,
					pass,
					entry.Matrices.ViewProjection,
					entry.Frame,
					Result.Triangles,
					Result.ParticlesDrawn,
					Result.Culled,
					SceneLights,
					WorldColourTarget::Hdr
				);
			}
			if (RibbonCount > 0) {
				Result.DrawCalls += State->DrawRibbons(
					Command,
					pass,
					entry.Matrices.ViewProjection,
					entry.Frame,
					ribbonRuns,
					Result.Triangles,
					WorldColourTarget::Hdr
				);
			}
			drawInterface(true);
			SDL_EndGPURenderPass(pass);
			if (!RecordCaptureWeather(
					context,
					colour,
					depth,
					entry.Matrices.ViewProjection,
					entry.Frame,
					entry.Width,
					entry.Height,
					CurrentLighting
				))
				return false;
			if (root) {
				root->PreviousViewProjection = root->ViewProjection;
				root->PreviousSampling = root->Sampling;
				root->Slot = 1u - root->Slot;
				root->ViewProjection = entry.Matrices.ViewProjection;
				root->Sampling = root->ViewProjection;
				root->Ready = true;
				root->Signature = SurfaceSignature;
				root->Drawn = FrameSeconds;
			}
			if (mirror) {
				mirror->Sampling = entry.Matrices.ViewProjection;
				mirror->Ready = true;
			}
			if (entry.Kind == SurfaceCaptureKind::Portal) {
				++Result.PortalPasses;
			} else {
				++Result.SurfacePasses;
				SurfaceDepth.Resolved = std::max(SurfaceDepth.Resolved, entry.Depth);
			}
		}
		// Count actual lookup reads: the slot index replaces per-candidate scan comparisons.
		core::Metrics::Count("render.surface_lookup.probes", static_cast<double>(surfaceLookupProbes));
		// The initial source upload remains valid when no capture replaced the shared buffer.
		if (captureUploadedRibbons && !uploadRibbons(Request.RibbonVertices)) {
			return false;
		}
		return true;
	}
}
