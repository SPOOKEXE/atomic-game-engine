// The `particle-meshes` node: emitters with an `effects::ParticleMesh`, drawn into
// the planes the geometry pass filled, before anything lights them.
//
// The particles are the pool's own rows, stepped with the rest by
// `RenderParticles.cpp`, and the mesh is instanced over them. An emitter is culled
// as a whole and picks its near or far mesh as a whole, by the space its particles
// can reach, which the host knows without asking the device.
//
// The sun's near map takes the same meshes in `ShadowNodes.cpp`. Mirrors and
// wormhole cubes have no surface images, so there they are lit as they are drawn.

#include "RenderTypes.hpp"
#include "RendererAccess.hpp"
#include "SceneDepth.hpp"
#include "capture/PictureLighting.hpp"
#include "capture/ViewRecording.hpp"
#include "nodes/MeshParticleLimit.hpp"
#include "pipeline/RenderCounters.hpp"
#include "pipeline/TargetPipelines.hpp"
#include "presentation/ParticleCover.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/effects/Particles.hpp>
#include <engine/render/View.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <utility>
#include <vector>

namespace engine::render {
	namespace {
		// `particle-mesh.vert`'s block.
		struct MeshParticleUniforms {
			PassClip ViewProjection;
			glm::vec4 Mesh{};
			glm::vec4 Spin{};
			// x: the share that is thinned out.
			glm::vec4 Thin{};
		};
		static_assert(sizeof(MeshParticleUniforms) == 112);

		// The fragment shaders' `Material`.
		struct MeshParticleMaterial {
			glm::vec4 Colour{1.0f};
			glm::vec4 Surface{};
		};

		float DistanceTo(const core::AABB &bounds, const core::Vector3 &eye) {
			const core::Vector3 nearest = eye.Max(bounds.Minimum).Min(bounds.Maximum);
			return (nearest - eye).Magnitude();
		}

		// Whether nothing of a box is out of view.
		bool Inside(const graph::Frustum &frustum, const core::AABB &bounds) {
			for (int corner = 0; corner < 8; ++corner)
				if (!frustum.Contains(
						{(corner & 1) != 0 ? bounds.Maximum.X : bounds.Minimum.X,
						 (corner & 2) != 0 ? bounds.Maximum.Y : bounds.Minimum.Y,
						 (corner & 4) != 0 ? bounds.Maximum.Z : bounds.Minimum.Z}
					))
					return false;
			return true;
		}

		// How the shader turns a mesh. See `particle-mesh.vert`.
		glm::vec4 SpinOf(const ParticleBatch &batch) {
			if (batch.Orientation == effects::ParticleOrientation::VelocityParallel)
				return {0.0f, 1.0f, 0.0f, 2.0f};
			if (batch.Orientation == effects::ParticleOrientation::VelocityPerpendicular)
				return {0.0f, 0.0f, -1.0f, 3.0f};
			const core::Vector3 axis = batch.Mesh.SpinAxis.Unit();
			if (axis == core::Vector3{}) return {0.0f, 1.0f, 0.0f, 0.0f};
			return {axis.X, axis.Y, axis.Z, 1.0f};
		}
	}

	// The pipelines, made when the first mesh particle is drawn.
	struct ParticleMeshResources {
		TargetPipeline Surface, Shadow, Picture;
		bool Tried = false;
		bool Ready = false;
		// Neighbouring particles of one group that draw the same mesh.
		struct Run {
			uint32_t First = 0;
			uint32_t Count = 0;
			bool Far = false;
			// The share of them that is thinned out.
			float Gone = 0.0f;
		};
		// A group a picture sees, and its runs in `Runs`.
		struct Seen {
			const RendererAccess::Impl::ParticleGroup *Group = nullptr;
			const MeshEntry *Close = nullptr;
			const MeshEntry *Distant = nullptr;
			size_t FirstRun = 0;
			size_t RunCount = 0;
		};
		std::vector<Run> Runs;
		std::vector<Seen> Groups;
		// One for each run while a picture is over its limit.
		std::vector<MeshParticleShare> Shares;
		std::vector<uint32_t> Order;
		std::vector<float> Screens, Scratch;
		bool ToldOfMore = false;

		static ParticleMeshResources &Of(RendererAccess::Impl &state) {
			if (!state.ParticleMeshes) state.ParticleMeshes = std::make_shared<ParticleMeshResources>();
			return *state.ParticleMeshes;
		}

		bool Load(RendererAccess::Impl &state) {
			if (Tried) return Ready;
			Tried = true;
			SDL_GPUShader *const vertex =
				state.LoadShader("particle-mesh.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
			SDL_GPUShader *const surface =
				state.LoadShader("particle-mesh.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
			SDL_GPUShader *const shadowed =
				state.LoadShader("particle-mesh-shadow.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
			SDL_GPUShader *const pictured =
				state.LoadShader("particle-mesh-picture.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 3, 1);
			if (!vertex || !surface || !shadowed || !pictured) {
				ENGINE_WARN("mesh particles: their shaders did not load, so none is drawn");
				return false;
			}
			const std::array buffers{
				SDL_GPUVertexBufferDescription{
					0, sizeof(assets::MeshVertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0
				},
				SDL_GPUVertexBufferDescription{
					1, sizeof(effects::ParticleInstance), SDL_GPU_VERTEXINPUTRATE_INSTANCE, 0
				},
			};
			const std::array attributes{
				SDL_GPUVertexAttribute{
					0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(assets::MeshVertex, Position)
				},
				SDL_GPUVertexAttribute{
					1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(assets::MeshVertex, Normal)
				},
				SDL_GPUVertexAttribute{
					2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(assets::MeshVertex, TexCoord)
				},
				SDL_GPUVertexAttribute{
					3, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(effects::ParticleInstance, Position)
				},
				SDL_GPUVertexAttribute{
					4, 1, SDL_GPU_VERTEXELEMENTFORMAT_UINT, offsetof(effects::ParticleInstance, Size)
				},
				SDL_GPUVertexAttribute{
					5,
					1,
					SDL_GPU_VERTEXELEMENTFORMAT_UINT,
					offsetof(effects::ParticleInstance, RotationAndCell)
				},
				SDL_GPUVertexAttribute{
					6, 1, SDL_GPU_VERTEXELEMENTFORMAT_UINT, offsetof(effects::ParticleInstance, Colour)
				},
			};
			SDL_GPUGraphicsPipelineCreateInfo info{};
			info.vertex_shader = vertex;
			info.fragment_shader = surface;
			info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
			info.vertex_input_state.vertex_buffer_descriptions = buffers.data();
			info.vertex_input_state.num_vertex_buffers = Uint32(buffers.size());
			info.vertex_input_state.vertex_attributes = attributes.data();
			info.vertex_input_state.num_vertex_attributes = Uint32(attributes.size());
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_BACK;
			info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
			info.rasterizer_state.enable_depth_clip = true;
			info.depth_stencil_state.enable_depth_test = true;
			info.depth_stencil_state.enable_depth_write = true;
			info.depth_stencil_state.compare_op = SceneDepth::NEARER;
			info.target_info.color_target_descriptions = state.VariantGBufferTargets.data();
			info.target_info.num_color_targets = Uint32(state.VariantGBufferTargets.size());
			info.target_info.depth_stencil_format = state.DepthFormat;
			info.target_info.has_depth_stencil_target = true;
			Surface = state.Graphics.Create(info);

			SDL_GPUGraphicsPipelineCreateInfo shadow = info;
			shadow.fragment_shader = shadowed;
			// A shard is often one open sheet.
			shadow.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			// A caster nearer the sun than the map still lands in it, as a part does.
			shadow.rasterizer_state.enable_depth_clip = false;
			shadow.depth_stencil_state.compare_op = OwnDepth::NEARER;
			shadow.target_info.color_target_descriptions = nullptr;
			shadow.target_info.num_color_targets = 0;
			shadow.target_info.depth_stencil_format = state.ShadowFormat;
			Shadow = state.Graphics.Create(shadow, PackDepthFormat(state.ShadowFormat));

			SDL_GPUColorTargetDescription colour{};
			colour.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			SDL_GPUGraphicsPipelineCreateInfo picture = info;
			picture.fragment_shader = pictured;
			picture.target_info.color_target_descriptions = &colour;
			picture.target_info.num_color_targets = 1;
			Picture = state.Graphics.Create(picture, PackTargetFormats(colour.format, state.DepthFormat));

			for (SDL_GPUShader *shader : {vertex, surface, shadowed, pictured})
				state.Graphics.ReleaseShader(shader);
			Ready = Surface != nullptr && Shadow != nullptr && Picture != nullptr;
			if (!Ready) ENGINE_WARN("mesh particles: a pipeline was refused: {}", SDL_GetError());
			return Ready;
		}
	};

	bool Renderer::Impl::HasMeshParticles(bool casting) const {
		if (ActiveParticleWorld == nullptr) return false;
		const auto &batches = ActiveParticleWorld->PreparedBatches;
		return std::ranges::any_of(ActiveParticleWorld->PreparedGroups, [&](const ParticleGroup &group) {
			const ParticleBatch &batch = batches[group.Batch];
			return batch.Solid() && (!casting || batch.Mesh.CastShadow);
		});
	}

	void Renderer::Impl::DrawMeshParticles(
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		ParticleMeshLook look,
		const glm::mat4 &viewProjection,
		const scene::Viewer &viewer,
		TargetFormats formats,
		FrameResult &result
	) {
		const bool casting = look == ParticleMeshLook::Shadow;
		if (!HasMeshParticles(casting)) return;
		ParticleMeshResources &resources = ParticleMeshResources::Of(*this);
		if (!resources.Load(*this)) return;
		ENGINE_PROFILE_CAT("draw mesh particles", core::ProfileCategory::Particles);
		ENGINE_DELTA("render.particles.meshes.plan");
		ParticleWorld &world = *ActiveParticleWorld;
		const CoverView cover(viewProjection);
		const graph::Frustum frustum = graph::Frustum::FromViewProjection(viewProjection);
		const double seconds = world.Pool.SimulatedSeconds;
		const scene::Viewer afar = viewer.Afar();
		const auto trianglesOf = [](const MeshEntry &entry) {
			if (entry.Runs.empty()) return entry.Whole.IndexCount / 3;
			uint32_t count = 0;
			for (const MeshRange &range : entry.Runs)
				count += range.IndexCount / 3;
			return count;
		};

		// Fills `Groups` and `Runs` with what is in view and returns its triangles. With
		// `apart` every emitter is a run of its own, and has a share.
		// `most` is the screens they could cover if the eye stood in the middle of each.
		uint64_t offered = 0;
		float most = 0.0f;
		const auto collect = [&](bool apart) {
			offered = 0;
			most = 0.0f;
			resources.Groups.clear();
			resources.Runs.clear();
			resources.Shares.clear();
			uint64_t triangles = 0;
			for (const ParticleGroup &group : world.PreparedGroups) {
				const ParticleBatch &batch = world.PreparedBatches[group.Batch];
				if (!batch.Solid() || (casting && !batch.Mesh.CastShadow)) continue;

				const auto mesh = [&](core::Name name) -> const MeshEntry * {
					if (!name.IsValid()) return nullptr;
					const core::Name owner = ViewMeshOwner(name, ActiveContentOwner, batch.SourceWorld);
					if (!Meshes.Has(name, owner)) return nullptr;
					const MeshEntry &entry = Meshes.Resolve(name, owner);
					// A packed mesh has no vertex buffer this pass could read.
					return entry.Packed || entry.Whole.IndexCount == 0 ? nullptr : &entry;
				};
				const MeshEntry *const close = mesh(batch.Mesh.Mesh);
				const MeshEntry *distant = mesh(batch.Mesh.FarMesh);
				if (distant == nullptr) distant = close;
				if (distant == nullptr) continue;
				offered += group.Count;
				const uint32_t farTriangles = trianglesOf(*distant),
							   nearTriangles = close != nullptr ? trianglesOf(*close) : farTriangles;

				const bool ranged = batch.Mesh.MaxDistance > 0.0f || distant != close;
				// Emitters that look alike are asked about together before one by one.
				const bool settledGroup = group.Cullable && seconds >= group.CullableAfter;
				if (!ParticleDrawVisible(group.Bounds, settledGroup, frustum)) continue;
				// The one for afar is taken to have the shape of the other.
				const float shape = MeshCover((close != nullptr ? close : distant)->Extent);
				most += cover.MostOf(float(group.Count), group.Area * shape, group.Density * shape);
				ParticleMeshResources::Seen seen{&group, close, distant, resources.Runs.size(), 0};
				const auto add = [&](uint32_t first, uint32_t count, bool far, bool join) {
					triangles += uint64_t(far ? farTriangles : nearTriangles) * count;
					if (join && resources.Runs.size() > seen.FirstRun) {
						ParticleMeshResources::Run &last = resources.Runs.back();
						if (last.Far == far && last.First + last.Count == first) {
							last.Count += count;
							return;
						}
					}
					resources.Runs.push_back({first, count, far});
				};
				const bool whole = !apart && settledGroup && !ranged && Inside(frustum, group.Bounds);
				if (whole) add(group.First, group.Count, close == nullptr, false);
				for (uint32_t offset = 0; !whole && offset < group.SpanCount; ++offset) {
					const ParticleCullSpan &span = world.PreparedSpans[group.FirstSpan + offset];
					const bool settled = span.Cullable && seconds >= span.CullableAfter;
					// Particles keep the box they were born under until its last one dies.
					const float away = ranged && settled
										   ? DistanceTo(span.Bounds, afar.Position) * afar.DistanceScale()
										   : 0.0f;
					if (!ParticleDrawVisible(span.Bounds, settled, frustum) ||
						(batch.Mesh.MaxDistance > 0.0f && away > batch.Mesh.MaxDistance))
						continue;
					const bool far = close == nullptr || (distant != close && away > batch.Mesh.FarDistance);
					add(span.First, span.Count, far, !apart);
					// The box says well enough who is further, trusted or not. One that has
					// none counts as near.
					if (!apart) continue;
					const ParticleCloud *const cloud =
						world.Pool.CullRecords[world.PreparedBatches[span.Batch].Index].CloudAt(seconds);
					resources.Shares.push_back(
						{.Distance = span.Cullable ? DistanceTo(span.Bounds, afar.Position) : 0.0f,
						 .NearTriangles = nearTriangles,
						 .FarTriangles = farTriangles,
						 .Far = far,
						 .Count = span.Count,
						 .Screens = cloud != nullptr ? cover.ShareOf(*cloud) * shape : 0.0f}
					);
				}
				seen.RunCount = resources.Runs.size() - seen.FirstRun;
				if (seen.RunCount > 0) resources.Groups.push_back(seen);
			}
			return triangles;
		};
		const bool triangles = collect(false) > MAXIMUM_MESH_PARTICLE_TRIANGLES;
		if (triangles || most > MAXIMUM_MESH_PARTICLE_SCREENS) {
			ENGINE_PROFILE_CAT("limit mesh particles", core::ProfileCategory::Particles);
			(void)collect(true);
			// Each picture over its limit adds its own, so a shadow counts beside the view.
			if (triangles) {
				const MeshParticleCut cut =
					LimitMeshParticles(resources.Shares, MAXIMUM_MESH_PARTICLE_TRIANGLES, resources.Order);
				Count(RenderCounter::MeshParticlesCut, cut.Gone);
				Count(RenderCounter::MeshParticlesMadeFar, cut.MadeFar);
				core::FrameGraph::Count(
					"mesh particles cut", core::ProfileCategory::Particles, double(cut.Gone)
				);
				core::FrameGraph::Count(
					"mesh particles made far", core::ProfileCategory::Particles, double(cut.MadeFar)
				);
			}
			if (const uint64_t thinned = ThinMeshParticles(
					resources.Shares, MAXIMUM_MESH_PARTICLE_SCREENS, resources.Screens, resources.Scratch
				)) {
				Count(RenderCounter::ParticlesThinned, thinned);
				core::FrameGraph::Count(
					"particles thinned", core::ProfileCategory::Particles, double(thinned)
				);
				TellOfThinning(world);
			}
			// Neighbours that kept all they had are one draw again.
			size_t kept = 0;
			for (ParticleMeshResources::Seen &seen : resources.Groups) {
				const size_t first = kept;
				for (size_t at = seen.FirstRun; at < seen.FirstRun + seen.RunCount; ++at) {
					const MeshParticleShare &share = resources.Shares[at];
					if (share.Count == 0) continue;
					const uint32_t start = resources.Runs[at].First;
					if (kept > first) {
						ParticleMeshResources::Run &last = resources.Runs[kept - 1];
						if (last.Far == share.Far && last.Gone == share.Gone &&
							last.First + last.Count == start) {
							last.Count += share.Count;
							continue;
						}
					}
					resources.Runs[kept++] = {start, share.Count, share.Far, share.Gone};
				}
				seen.FirstRun = first;
				seen.RunCount = kept - first;
			}
			resources.Runs.resize(kept);
			if (triangles && !std::exchange(resources.ToldOfMore, true))
				ENGINE_WARN(
					"mesh particles: a view has more than {} triangles of them; the furthest emitters take "
					"their FarMesh, then lose particles",
					MAXIMUM_MESH_PARTICLE_TRIANGLES
				);
		}
		if (!casting) {
			uint64_t drawn = 0;
			for (const auto &run : resources.Runs)
				drawn += run.Count - ThinnedCount(run.Count, run.Gone);
			result.ParticlesDrawn += uint32_t(drawn);
			result.Culled += uint32_t(offered - drawn);
		}
		if (resources.Runs.empty()) return;

		bool bound = false;
		for (const ParticleMeshResources::Seen &seen : resources.Groups) {
			const ParticleBatch &batch = world.PreparedBatches[seen.Group->Batch];
			const MeshEntry *const close = seen.Close, *const distant = seen.Distant;
			const std::span runs = std::span(resources.Runs).subspan(seen.FirstRun, seen.RunCount);

			if (!bound) {
				Graphics.Bind(
					pass,
					look == ParticleMeshLook::Surface ? resources.Surface
					: casting						  ? resources.Shadow
													  : resources.Picture,
					formats
				);
				const std::array vertices{
					SDL_GPUBufferBinding{Meshes.Vertices(), 0}, SDL_GPUBufferBinding{world.Buffer, 0}
				};
				const SDL_GPUBufferBinding indices{Meshes.Indices(), 0};
				SDL_BindGPUVertexBuffers(pass, 0, vertices.data(), Uint32(vertices.size()));
				SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
				bound = true;
			}

			for (const bool far : {false, true}) {
				if (std::ranges::none_of(runs, [&](const auto &run) { return run.Far == far; })) continue;
				const MeshEntry &entry = far ? *distant : *close;
				const float longest =
					2.0f * std::max({entry.Extent.X, entry.Extent.Y, entry.Extent.Z, 1e-5f});
				MeshParticleUniforms uniforms{
					casting ? PassClip::OfOwnDepth(viewProjection) : PassClip::OfScene(viewProjection),
					{entry.Centre.X, entry.Centre.Y, entry.Centre.Z, 1.0f / longest},
					SpinOf(batch)
				};
				SDL_PushGPUVertexUniformData(command, 0, &uniforms, sizeof(uniforms));
				const auto draw = [&](const MeshRange &range,
									  core::Name image,
									  const std::array<float, 4> &tint) {
					if (range.IndexCount == 0) return;
					// The emitter's own texture dresses the whole mesh.
					if (batch.Texture.IsValid()) image = batch.Texture;
					SDL_GPUTexture *texture = nullptr;
					if (image.IsValid()) {
						const core::Name owner = ParticleTextureOwner(
							image, ActiveContentOwner, batch.SourceWorld, ActiveImageGraphWorld
						);
						texture = Textures.Find(image, owner);
						if (texture == nullptr && !Textures.Expecting(image, owner))
							texture = Textures.Missing();
					}
					const SDL_GPUTextureSamplerBinding binding{
						texture != nullptr ? texture : FallbackTexture, Textures.Sampler()
					};
					SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
					const MeshParticleMaterial material{
						{tint[0], tint[1], tint[2], texture != nullptr ? 1.0f : 0.0f},
						{batch.Mesh.Roughness, batch.Mesh.Metalness, batch.Glow, 0.0f}
					};
					// The lit look's own uniforms come first; see `particle-mesh-picture.frag`.
					SDL_PushGPUFragmentUniformData(
						command, look == ParticleMeshLook::Picture ? 2 : 0, &material, sizeof(material)
					);
					for (const auto &run : runs) {
						if (run.Far != far) continue;
						if (run.Gone != uniforms.Thin.x) {
							uniforms.Thin.x = run.Gone;
							SDL_PushGPUVertexUniformData(command, 0, &uniforms, sizeof(uniforms));
						}
						SDL_DrawGPUIndexedPrimitives(
							pass, range.IndexCount, run.Count, range.FirstIndex, range.VertexOffset, run.First
						);
						result.DrawCalls++;
						if (!casting) result.Triangles += uint64_t(range.IndexCount / 3) * run.Count;
					}
				};
				if (entry.Runs.empty()) draw(entry.Whole, {}, {1.0f, 1.0f, 1.0f, 1.0f});
				for (size_t run = 0; run < entry.Runs.size(); ++run)
					draw(
						entry.Runs[run],
						run < entry.Textures.size() ? entry.Textures[run] : core::Name{},
						run < entry.Colours.size() ? entry.Colours[run] : std::array{1.0f, 1.0f, 1.0f, 1.0f}
					);
			}
		}
	}

	void ViewRecording::RegisterParticleMeshNodes(ContextNodeTable<ViewRecording> &frameNodes) {
		frameNodes.Set(core::Name("particle-meshes"), &ViewRecording::RecordNodeParticleMeshes);
	}

	bool ViewRecording::RecordNodeParticleMeshes(const graph::RunContext &context) {
		if (Prepared.ParticleCount == 0 || !State->HasMeshParticles(false)) return true;
		EnterNamedPass(context.Name);
		TargetFormats formats;
		SDL_GPURenderPass *const pass = OpenSurfacePass(formats);
		if (pass == nullptr) return false;
		State->DrawMeshParticles(
			Live.Command,
			pass,
			ParticleMeshLook::Surface,
			Prepared.Matrices.ViewProjection,
			Input.VisibilityViewer,
			formats,
			Result
		);
		SDL_EndGPURenderPass(pass);
		return true;
	}

	void ViewRecording::DrawPictureMeshParticles(
		const ForwardPicture &picture, const LightingUniforms &lighting, SDL_GPURenderPass *pass
	) {
		if (Prepared.ParticleCount == 0 || !GraphEnabled(core::Name("particle-meshes")) ||
			!State->HasMeshParticles(false))
			return;
		PictureLighting light = LightForwardPicture(picture, lighting);
		light.Push(Live.Command);
		const std::array images{light.Shadow, light.Clouds};
		SDL_BindGPUFragmentSamplers(pass, 1, images.data(), Uint32(images.size()));
		SDL_GPUBuffer *const crowns = State->CrownRowsBound();
		SDL_BindGPUFragmentStorageBuffers(pass, 0, &crowns, 1);
		State->DrawMeshParticles(
			Live.Command,
			pass,
			ParticleMeshLook::Picture,
			picture.Rows.ViewProjection,
			picture.Viewer,
			PackTargetFormats(picture.Colour.Format, picture.Rows.Depth.Format),
			Result
		);
		// The mesh pass left its own buffers and uniforms bound.
		PrimeScenePass(pass, Prepared.SceneLights, WorldColourTarget::Hdr, State->ActiveFormats);
	}
}
