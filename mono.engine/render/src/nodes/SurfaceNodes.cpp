#include "capture/ViewRecording.hpp"
#include "diagnostics/GpuTransfers.hpp"

#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/graph/Frustum.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>

namespace engine::render {

	void ViewRecording::RegisterSurfaceNodes(ContextNodeTable<ViewRecording> &nodes) {
		nodes.Set(core::Name("surface-capture"), &ViewRecording::RecordNodeSurfaceCapture);
	}

	bool ViewRecording::RecordNodeSurfaceCapture(const graph::RunContext &context) {
		ENGINE_PROFILE("capture surfaces");
		EnterNamedPass(context.Name);
		auto &bank = *Bank;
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
			gpu::UploadBuffer(copy, &source, &destination, true, "surface ribbon vertices");
			SDL_EndGPUCopyPass(copy);
			Result.UploadedBytes += destination.size;
			captureUploadedRibbons = true;
			return true;
		};
		// Where each capture's picture went this frame, when it went into an
		// atlas page: the page and the picture's rectangle there, in UV.
		static thread_local std::vector<Impl::SurfaceImageView> placed;
		placed.assign(captures.Entries.size(), Impl::SurfaceImageView{});
		const auto imageOf = [&](uint16_t index) -> Impl::SurfaceImageView {
			if (placed[index].Texture != nullptr) {
				return placed[index];
			}
			const SurfaceCaptureEntry &entry = captures.Entries[index];
			if (entry.Depth == 1) {
				return State->SurfaceImage(bank, bank.Surfaces[entry.Slot]);
			}
			return {bank.Mirrors[CaptureLevels - entry.Depth].Targets[entry.Slot].Colour};
		};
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
					State->SceneOrder[slot] >= State->SceneInstances.size() ||
					State->SlotMesh[slot] == nullptr ||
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
			const SurfaceView *surface = surfaceOf[slot];
			if (surface == nullptr) {
				const auto &run = Plan.Runs[slot];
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
				paneHullRange.push_back(bounded ? hullOf(run) : std::pair{0u, UNBOUNDED_HULL});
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
		// Everything one capture draws, into an open pass whose viewport is
		// already its rectangle. `cornerX`, `cornerY` is where that rectangle
		// starts in the target, for the shaders that read pixel positions.
		const auto drawCapture = [&](const SurfaceCaptureEntry &entry,
									 SDL_GPURenderPass *pass,
									 uint32_t cornerX = 0,
									 uint32_t cornerY = 0) {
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
			const uint32_t filter = Request.Surfaces[entry.Source].TagFilter;
			const FrameUniforms frame{entry.Matrices.ViewProjection, LightViewProjection, glm::mat4{1}};
			SDL_PushGPUVertexUniformData(Command, 0, &frame, sizeof(frame));
			auto lighting = LightingAt(entry.Frame.Position, 0, 1);
			lighting.Mirror.w = float(cornerX + cornerY * 4096);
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
				++surfaceLookupProbes;
				const SurfaceView *surface = surfaceOf[slot];
				if (surface == nullptr) {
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
				const auto centre = surface->PaneCentre;
				const auto first = surface->PaneFirst;
				const auto second = surface->PaneSecond;
				// A bounding-sphere test first, which rejects most panes for a
				// fraction of the exact clip's cost.
				const float radius = std::sqrt(first.Dot(first) + second.Dot(second));
				if (!frustum.Intersects(centre, radius) ||
					!graph::VisiblePane(entry.Matrices.ViewProjection, centre, first, second)) {
					return;
				}
				const uint16_t childIndex = entry.Children[slot];
				if (batch && childIndex == NO_SURFACE_CAPTURE) {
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
					const Impl::SurfaceImageView image = imageOf(childIndex);
					texture = image.Texture;
					paneLighting.SurfaceRect = image.Rect;
					paneLighting.Flags.z = 1;
					paneLighting.Flags.w = surface->ImageOpacity;
					paneFrame.SurfaceViewProjection = child.Matrices.ViewProjection;
				}
				paneLighting.Mirror.x = float(surface->Effect);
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
				std::sort(
					terminalPanes.begin(), terminalPanes.end(), [](const auto &left, const auto &right) {
						if (left.Plain != right.Plain) return left.Plain;
						return left.Effect != right.Effect ? left.Effect < right.Effect
														   : left.First < right.First;
					}
				);
				for (size_t begin = 0; begin < terminalPanes.size();) {
					size_t end = begin;
					uint32_t last = 0;
					while (end < terminalPanes.size() &&
						   terminalPanes[end].Plain == terminalPanes[begin].Plain &&
						   terminalPanes[end].Effect == terminalPanes[begin].Effect) {
						last = std::max(last, terminalPanes[end].First + terminalPanes[end].Count);
						++end;
					}
					if (paneMask.size() < last) {
						paneMask.resize(last, 0u);
					}
					for (size_t at = begin; at < end; ++at) {
						std::fill_n(
							paneMask.begin() + terminalPanes[at].First, terminalPanes[at].Count, uint8_t{1}
						);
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
						std::fill_n(
							paneMask.begin() + terminalPanes[at].First, terminalPanes[at].Count, uint8_t{0}
						);
					}
					begin = end;
				}
			}
			// Each recursive capture owns its reflected eye and oblique pane clip.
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
					Request.RibbonRuns,
					Result.Triangles,
					WorldColourTarget::Hdr
				);
			}
			drawInterface(true);
			return true;
		};
		// What a finished capture records: a root slot's new picture and the
		// depth the frame reached.
		const auto finishCapture = [&](const SurfaceCaptureEntry &entry) {
			if (entry.Depth == 1) {
				Impl::SurfaceSlotState *const root = &bank.Surfaces[entry.Slot];
				root->PreviousViewProjection = root->ViewProjection;
				root->PreviousSampling = root->Sampling;
				root->Slot = 1u - root->Slot;
				root->ViewProjection = entry.Matrices.ViewProjection;
				root->Sampling = root->ViewProjection;
				root->Ready = true;
				root->Signature = SurfaceSignature;
				root->Drawn = FrameSeconds;
			}
			++Result.SurfacePasses;
			SurfaceDepth.Resolved = std::max(SurfaceDepth.Resolved, entry.Depth);
		};
		// One capture inside an open atlas page pass, at `x`, `y` of the page.
		const auto captureInto = [&](const SurfaceCaptureEntry &entry,
									 SDL_GPURenderPass *pass,
									 uint32_t x,
									 uint32_t y) {
			const SDL_GPUViewport viewport{float(x), float(y), float(entry.Width), float(entry.Height), 0, 1};
			const SDL_Rect scissor{int(x), int(y), int(entry.Width), int(entry.Height)};
			SDL_SetGPUViewport(pass, &viewport);
			SDL_SetGPUScissor(pass, &scissor);
			PrimeScenePass(pass, SceneLights, WorldColourTarget::Hdr);
			if (!drawCapture(entry, pass, x, y)) {
				return false;
			}
			finishCapture(entry);
			return true;
		};
		// Opens a pass on an atlas page. A root page keeps its other cells'
		// pictures, so each cell about to be drawn is cleared on its own.
		const auto openPage = [&](SDL_GPUTexture *page, std::span<const SDL_Rect> cleared) {
			auto *pass = OpenScenePass(
				page,
				bank.AtlasDepth,
				false,
				nullptr,
				SceneLights,
				nullptr,
				WorldColourTarget::Hdr,
				false,
				!cleared.empty()
			);
			if (pass == nullptr || cleared.empty()) {
				return pass;
			}
			State->BindPipeline(pass, State->CaptureClearPipeline, Impl::PipelineFamily::Other);
			const glm::vec4 fog{State->FogColour.r, State->FogColour.g, State->FogColour.b, 1.0f};
			SDL_PushGPUFragmentUniformData(Command, 0, &fog, sizeof(fog));
			for (const SDL_Rect &cell : cleared) {
				const SDL_GPUViewport viewport{float(cell.x), float(cell.y), float(cell.w), float(cell.h), 0, 1};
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
			if (entry.Depth == 1 && bank.Surfaces[entry.Slot].Atlas) {
				const CaptureCells::Cell &cell = *bank.Surfaces[entry.Slot].Atlas;
				const SDL_Rect cleared{int(cell.X), int(cell.Y), int(entry.Width), int(entry.Height)};
				auto *pass = openPage(bank.RootPages[cell.Page], std::span(&cleared, 1));
				if (pass == nullptr) {
					return false;
				}
				const bool drawn = captureInto(entry, pass, cell.X, cell.Y);
				SDL_EndGPURenderPass(pass);
				return drawn;
			}
			const uint32_t level = CaptureLevels - entry.Depth;
			SDL_GPUTexture *colour = nullptr;
			SDL_GPUTexture *depth = nullptr;
			Impl::MirrorTarget *mirror = nullptr;
			if (entry.Depth == 1) {
				Impl::SurfaceSlotState &root = bank.Surfaces[entry.Slot];
				colour = root.Texture[1u - root.Slot];
				depth = root.Depth;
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
			if (RibbonCount > 0) {
				if (!effects::FaceRibbonVertices(
						Request.RibbonVertices, Request.RibbonRuns, entry.Frame.Position, bank.CaptureRibbons
					) ||
					!uploadRibbons(bank.CaptureRibbons)) {
					return false;
				}
			}
			const SDL_GPUViewport viewport{0, 0, float(entry.Width), float(entry.Height), 0, 1};
			auto *pass = OpenScenePass(
				colour, depth, false, &viewport, SceneLights, nullptr, WorldColourTarget::Hdr, true
			);
			if (pass == nullptr) {
				return false;
			}
			const bool drawn = drawCapture(entry, pass);
			SDL_EndGPURenderPass(pass);
			if (!drawn || !RecordCaptureWeather(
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
			if (mirror) {
				mirror->Sampling = entry.Matrices.ViewProjection;
				mirror->Ready = true;
			}
			finishCapture(entry);
			return true;
		};
		// **Atlas pages, several captures to a pass.** Deeper captures are
		// packed afresh each frame, one depth at a time from the deepest, each
		// depth on pages of its own: a capture samples only its children, one
		// depth below, whose pages are finished by then. Root slots keep their
		// cells across frames and are drawn last, one pass per root page.
		static thread_local std::vector<uint16_t> deeper;
		static thread_local std::vector<std::pair<uint32_t, uint32_t>> sizes;
		static thread_local std::vector<CaptureRegion> regions;
		static thread_local std::vector<uint16_t> rootOrder;
		static thread_local std::vector<SDL_Rect> cleared;
		deeper.clear();
		bool packed = AtlasCaptures && State->EnsureAtlasDepth(bank);
		for (const uint16_t index : captures.Postorder) {
			const auto &entry = captures.Entries[index];
			if (packed && refresh[entry.RootSlot] && entry.Depth > 1) {
				deeper.push_back(index);
				packed = entry.Width <= CAPTURE_ATLAS_PAGE && entry.Height <= CAPTURE_ATLAS_PAGE;
			}
		}
		if (!packed) {
			for (const uint16_t index : captures.Postorder) {
				const auto &entry = captures.Entries[index];
				if (refresh[entry.RootSlot] && !captureAlone(entry)) {
					return false;
				}
			}
		} else {
			ENGINE_PROFILE_CAT("capture atlas pages", core::ProfileCategory::Render);
			std::stable_sort(deeper.begin(), deeper.end(), [&](uint16_t left, uint16_t right) {
				return captures.Entries[left].Depth > captures.Entries[right].Depth;
			});
			size_t firstPage = 0;
			for (size_t begin = 0; begin < deeper.size();) {
				const uint32_t depth = captures.Entries[deeper[begin]].Depth;
				size_t end = begin;
				sizes.clear();
				while (end < deeper.size() && captures.Entries[deeper[end]].Depth == depth) {
					const auto &entry = captures.Entries[deeper[end]];
					sizes.emplace_back(entry.Width, entry.Height);
					++end;
				}
				const auto pages = PackCaptureShelves(sizes, regions);
				if (!pages) {
					return false;
				}
				for (uint32_t page = 0; page < *pages; ++page) {
					SDL_GPUTexture *const texture = State->EnsureAtlasPage(bank.FramePages, firstPage + page);
					if (texture == nullptr) {
						return false;
					}
					auto *pass = openPage(texture, {});
					if (pass == nullptr) {
						return false;
					}
					for (size_t at = begin; at < end; ++at) {
						const CaptureRegion &region = regions[at - begin];
						if (region.Page != page) {
							continue;
						}
						const uint16_t index = deeper[at];
						const auto &entry = captures.Entries[index];
						if (!captureInto(entry, pass, region.X, region.Y)) {
							SDL_EndGPURenderPass(pass);
							return false;
						}
						const auto side = float(CAPTURE_ATLAS_PAGE);
						placed[index] = {
							texture,
							glm::vec4{
								float(region.X) / side,
								float(region.Y) / side,
								float(entry.Width) / side,
								float(entry.Height) / side
							},
						};
					}
					SDL_EndGPURenderPass(pass);
				}
				firstPage += *pages;
				begin = end;
			}
			// Roots in a cell, by page; the rest alone.
			rootOrder.clear();
			for (const uint16_t index : captures.Postorder) {
				const auto &entry = captures.Entries[index];
				if (!refresh[entry.RootSlot] || entry.Depth != 1) {
					continue;
				}
				if (!bank.Surfaces[entry.Slot].Atlas) {
					if (!captureAlone(entry)) {
						return false;
					}
					continue;
				}
				rootOrder.push_back(index);
			}
			const auto pageOf = [&](uint16_t index) {
				return bank.Surfaces[captures.Entries[index].Slot].Atlas->Page;
			};
			std::stable_sort(rootOrder.begin(), rootOrder.end(), [&](uint16_t left, uint16_t right) {
				return pageOf(left) < pageOf(right);
			});
			for (size_t begin = 0; begin < rootOrder.size();) {
				const uint32_t page = pageOf(rootOrder[begin]);
				size_t end = begin;
				cleared.clear();
				while (end < rootOrder.size() && pageOf(rootOrder[end]) == page) {
					const auto &entry = captures.Entries[rootOrder[end]];
					const CaptureCells::Cell &cell = *bank.Surfaces[entry.Slot].Atlas;
					cleared.push_back({int(cell.X), int(cell.Y), int(entry.Width), int(entry.Height)});
					++end;
				}
				auto *pass = openPage(bank.RootPages[page], cleared);
				if (pass == nullptr) {
					return false;
				}
				for (size_t at = begin; at < end; ++at) {
					const auto &entry = captures.Entries[rootOrder[at]];
					const CaptureCells::Cell &cell = *bank.Surfaces[entry.Slot].Atlas;
					if (!captureInto(entry, pass, cell.X, cell.Y)) {
						SDL_EndGPURenderPass(pass);
						return false;
					}
				}
				SDL_EndGPURenderPass(pass);
				begin = end;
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
