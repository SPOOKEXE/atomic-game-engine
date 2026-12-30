#include "BodyWorld.hpp"

#include "RendererState.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "diagnostics/SubmissionTimings.hpp"
#include "raytrace/RayScene.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/physics/Shapes.hpp>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace engine::render {
	namespace {
		// Rows of the world's shapes: the unit cube, the unit cylinder, then hulls.
		constexpr uint32_t CUBE_SHAPE = 0, CYLINDER_SHAPE = 1, FIRST_HULL_SHAPE = 2;
		constexpr uint32_t MOST_WORLD_SHAPES = 1024;
		// Sides of the prism a cylinder collides as.
		constexpr uint32_t CYLINDER_SIDES = 12;

		glm::vec3 Glm(const core::Vector3 &v) {
			return {v.X, v.Y, v.Z};
		}

		// At most a body hull's corners: the furthest points along 26 directions.
		std::vector<core::Vector3> FewerCorners(std::span<const core::Vector3> points) {
			if (points.size() <= scene::MAX_GPU_BODY_HULL_POINTS) return {points.begin(), points.end()};
			std::vector<core::Vector3> kept;
			for (const int count : {26, 14}) {
				kept.clear();
				for (int x = -1; x <= 1; ++x)
					for (int y = -1; y <= 1; ++y)
						for (int z = -1; z <= 1; ++z) {
							const int axes = std::abs(x) + std::abs(y) + std::abs(z);
							if (axes == 0 || (count == 14 && axes == 2)) continue;
							const core::Vector3 way{float(x), float(y), float(z)};
							const auto far = std::max_element(
								points.begin(),
								points.end(),
								[&](const core::Vector3 &a, const core::Vector3 &b) {
									return a.Dot(way) < b.Dot(way);
								}
							);
							if (std::find(kept.begin(), kept.end(), *far) == kept.end()) kept.push_back(*far);
						}
				if (kept.size() <= scene::MAX_GPU_BODY_HULL_POINTS) break;
			}
			kept.resize(std::min(kept.size(), scene::MAX_GPU_BODY_HULL_POINTS));
			return kept;
		}

		BodyShapeRow HullRow(std::span<const core::Vector3> points) {
			scene::GpuBodyShape shape;
			shape.Kind = scene::GpuBodyShapeKind::Hull;
			shape.Density = 1.0f;
			shape.Points = FewerCorners(points);
			return BodyShapeRowOf(shape);
		}

		core::AABB LocalBox(const GpuBodyObstacle &row) {
			if (row.Geometry != nullptr && !row.Geometry->Points.empty()) {
				core::Vector3 low = row.Geometry->Points.front(), high = low;
				for (const core::Vector3 &point : row.Geometry->Points) {
					low = low.Min(point);
					high = high.Max(point);
				}
				return core::AABB(low, high);
			}
			const core::Vector3 half = physics::ShapeHalfExtent(row.Shape, row.Extent);
			return core::AABB(-half, half);
		}

		BodyWake WorldBox(const core::CFrame &frame, const core::AABB &local) {
			const glm::vec3 low = Glm(local.Minimum), high = Glm(local.Maximum);
			BodyWake box{glm::vec3(1e30f), glm::vec3(-1e30f)};
			for (uint32_t corner = 0; corner < 8; ++corner) {
				const glm::vec3 at(
					corner & 1 ? high.x : low.x, corner & 2 ? high.y : low.y, corner & 4 ? high.z : low.z
				);
				const glm::vec3 placed = Glm(frame.PointToWorldSpace({at.x, at.y, at.z}));
				box.Low = glm::min(box.Low, placed);
				box.High = glm::max(box.High, placed);
			}
			return box;
		}

		bool SameRow(const GpuBodyObstacle &a, const GpuBodyObstacle &b) {
			return a.Shape == b.Shape && std::memcmp(&a.Frame, &b.Frame, sizeof(a.Frame)) == 0 &&
				   a.Extent == b.Extent && a.Geometry == b.Geometry;
		}

		// Adds `slot` to sorted runs of dirty rows.
		void MarkDirty(std::vector<std::pair<uint32_t, uint32_t>> &runs, uint32_t slot) {
			runs.push_back({slot, slot + 1});
		}

		void MergeRuns(std::vector<std::pair<uint32_t, uint32_t>> &runs) {
			std::sort(runs.begin(), runs.end());
			size_t kept = 0;
			for (const auto &run : runs) {
				if (kept > 0 && run.first <= runs[kept - 1].second)
					runs[kept - 1].second = std::max(runs[kept - 1].second, run.second);
				else
					runs[kept++] = run;
			}
			runs.resize(kept);
		}
	}

	std::vector<uint32_t> BodyEdgeBits(std::span<const glm::vec3> points, std::span<const uint32_t> indices) {
		const size_t triangles = indices.size() / 3;
		// Corners welded where they are the same point.
		struct Hash {
			size_t operator()(const glm::vec3 &v) const {
				return std::hash<uint64_t>()(
					uint64_t(std::bit_cast<uint32_t>(v.x)) * 0x9E3779B97F4A7C15ull ^
					uint64_t(std::bit_cast<uint32_t>(v.y)) * 0xC2B2AE3D27D4EB4Full ^
					std::bit_cast<uint32_t>(v.z)
				);
			}
		};
		std::unordered_map<glm::vec3, uint32_t, Hash> welds;
		std::vector<uint32_t> weld(points.size());
		for (size_t index = 0; index < points.size(); ++index)
			weld[index] = welds.emplace(points[index], uint32_t(welds.size())).first->second;
		// Each edge by its two welded corners, low first, and the triangles on it.
		std::unordered_map<uint64_t, std::vector<uint32_t>> edges;
		const auto corner = [&](size_t triangle, uint32_t at) { return indices[triangle * 3 + at % 3]; };
		const auto keyOf = [&](size_t triangle, uint32_t edge) {
			const uint32_t a = weld[corner(triangle, edge)], b = weld[corner(triangle, edge + 1)];
			return uint64_t(std::min(a, b)) << 32 | std::max(a, b);
		};
		for (size_t triangle = 0; triangle < triangles; ++triangle)
			for (uint32_t edge = 0; edge < 3; ++edge)
				edges[keyOf(triangle, edge)].push_back(uint32_t(triangle));
		bool closed = true;
		for (const auto &[key, on] : edges)
			closed = closed && on.size() == 2;

		std::vector<uint32_t> bits(triangles, 0);
		for (size_t triangle = 0; triangle < triangles; ++triangle) {
			const glm::vec3 a = points[corner(triangle, 0)], b = points[corner(triangle, 1)],
							c = points[corner(triangle, 2)];
			const glm::vec3 normal = glm::cross(b - a, c - a);
			const float area = glm::length(normal);
			uint32_t front = 0, back = 0;
			for (uint32_t edge = 0; edge < 3; ++edge) {
				const std::vector<uint32_t> &on = edges[keyOf(triangle, edge)];
				bool fromFront = true, fromBack = true;
				if (on.size() == 2 && area > 0.0f) {
					const uint32_t other = on[0] == triangle ? on[1] : on[0];
					const glm::vec3 from = points[corner(triangle, edge)],
									to = points[corner(triangle, edge + 1)];
					// The neighbour's corner off the shared edge.
					glm::vec3 far = from;
					for (uint32_t at = 0; at < 3; ++at) {
						const uint32_t welded = weld[corner(other, at)];
						if (welded != weld[corner(triangle, edge)] &&
							welded != weld[corner(triangle, edge + 1)])
							far = points[corner(other, at)];
					}
					const glm::vec3 along = glm::normalize(to - from);
					const glm::vec3 off = far - from - along * glm::dot(far - from, along);
					const float drop = glm::dot(normal / area, far - from), reach = glm::length(off);
					// Bent away by more than about three degrees: an edge to touch.
					// Under that a ball is held by the faces, which `SEAM_REACH` in
					// `body-hull.glsl` carries past the seam. Change the two together.
					fromFront = drop < -0.05f * reach;
					fromBack = drop > 0.05f * reach;
				}
				front |= fromFront ? 1u << edge : 0u;
				// Turned round, edge 2 - n is the edge n was.
				back |= fromBack ? 1u << (2 - edge) : 0u;
			}
			bits[triangle] = front | back << BODY_EDGES_BACK_SHIFT | (closed ? BODY_MESH_CLOSED : 0u);
		}
		return bits;
	}

	RayScene *BodyWorld::Scene(RendererAccess::Impl &state, const GpuBodyWorld &world, bool make) {
		if (make) return &RaySceneFor(state, world.Id, world.Name);
		if (state.Rays == nullptr) return nullptr;
		for (RayTraceState::World &held : state.Rays->Worlds)
			if (held.Id == world.Id && held.Name == world.Name && held.Eye == 0 &&
				held.Scene->Serial == Serial)
				return held.Scene.get();
		return nullptr;
	}

	uint32_t BodyWorld::ShapeOf(const GpuBodyObstacle &row) {
		HeldShape &held = HeldShapes[row.Geometry.get()];
		if (held.Users++ > 0) return held.Row;
		held.Source = row.Geometry;
		held.Row = CUBE_SHAPE;
		uint32_t at = 0;
		if (!FreeShapes.empty()) {
			at = FreeShapes.back();
			FreeShapes.pop_back();
		} else if (Shapes.size() < MOST_WORLD_SHAPES) {
			at = uint32_t(Shapes.size());
			Shapes.emplace_back();
		} else {
			// Past the table it collides as its box.
			return held.Row;
		}
		Shapes[at] = HullRow(row.Geometry->Points);
		held.Row = at;
		MarkDirty(DirtyShapes, at);
		return held.Row;
	}

	void BodyWorld::Write(const Held &held) {
		const GpuBodyObstacle &row = held.Row;
		if (held.Slot >= Colliders.size()) Colliders.resize(held.Slot + 1);
		BodyCollider &out = Colliders[held.Slot];
		out = {};
		const glm::quat turn = row.Frame.Rotation();
		out.Position = glm::vec4(Glm(row.Frame.Position), row.Friction);
		out.Rotation = {turn.x, turn.y, turn.z, turn.w};
		out.Scale = glm::vec4(1.0f, 1.0f, 1.0f, row.Restitution);
		out.Linear = glm::vec4(Glm(row.Linear), 0.0f);
		out.Angular = glm::vec4(Glm(row.Angular), 0.0f);
		out.Info = {BODY_COLLIDER_CONVEX, CUBE_SHAPE, row.Layer, 0};
		switch (row.Shape) {
		case scene::ShapeKind::Sphere:
			out.Info[0] = BODY_COLLIDER_SPHERE;
			out.Scale.x = row.Extent.X;
			break;
		case scene::ShapeKind::Capsule:
			out.Info[0] = BODY_COLLIDER_CAPSULE;
			out.Scale.x = row.Extent.X;
			out.Scale.y = row.Extent.Y;
			break;
		case scene::ShapeKind::Cylinder:
			out.Info[1] = CYLINDER_SHAPE;
			out.Scale.x = out.Scale.z = row.Extent.X;
			out.Scale.y = row.Extent.Y;
			break;
		case scene::ShapeKind::Mesh:
			out.Info[0] = BODY_COLLIDER_MESH;
			break;
		case scene::ShapeKind::Hull: {
			const auto found = HeldShapes.find(row.Geometry.get());
			const uint32_t shape = found != HeldShapes.end() ? found->second.Row : CUBE_SHAPE;
			out.Info[1] = shape;
			if (shape == CUBE_SHAPE) {
				// Past the table: its box.
				const core::AABB box = LocalBox(row);
				out.Position = glm::vec4(
					Glm(row.Frame.PointToWorldSpace((box.Minimum + box.Maximum) * 0.5f)), row.Friction
				);
				out.Scale = glm::vec4(Glm((box.Maximum - box.Minimum) * 0.5f), row.Restitution);
			}
			break;
		}
		default:
			out.Scale = glm::vec4(Glm(row.Extent), row.Restitution);
			break;
		}
		MarkDirty(DirtyColliders, held.Slot);
	}

	bool BodyWorld::Sync(
		RendererAccess::Impl &state, const GpuBodyWorld &world, const GpuBodyObstacles &obstacles
	) {
		ENGINE_PROFILE_CAT("device body world", core::ProfileCategory::Render);
		Wakes.clear();
		World = world;
		RayScene &scene = *Scene(state, world, true);
		GeometryScene &geometry = scene.Geometry;
		if (scene.Serial != Serial) {
			// A new scene holds none of ours.
			Serial = scene.Serial;
			for (Held &held : Rows)
				Wakes.push_back(held.Box);
			Rows.clear();
			Meshes.clear();
			HeldShapes.clear();
			FreeShapes.clear();
			Shapes.clear();
			Cube = ~0u;
			Revision = ~0ull;
			DirtyColliders.push_back({0, uint32_t(Colliders.size())});
		}
		if (Cube == ~0u) {
			GeometryMesh cube;
			for (uint32_t corner = 0; corner < 8; ++corner)
				cube.Positions.push_back(
					{corner & 1 ? 1.0f : -1.0f, corner & 2 ? 1.0f : -1.0f, corner & 4 ? 1.0f : -1.0f}
				);
			cube.Indices = {0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 4, 1, 5, 4,
							2, 6, 3, 3, 6, 7, 0, 4, 2, 2, 4, 6, 1, 3, 5, 3, 7, 5};
			Cube = geometry.AddMesh(std::move(cube));
		}
		if (Shapes.size() < FIRST_HULL_SHAPE) {
			scene::GpuBodyShape cube;
			cube.Kind = scene::GpuBodyShapeKind::Box;
			cube.HalfExtent = {1.0f, 1.0f, 1.0f};
			cube.Density = 1.0f;
			std::vector<core::Vector3> prism;
			for (uint32_t side = 0; side < CYLINDER_SIDES; ++side) {
				// Corners on the circle's outside, so the prism holds the cylinder's
				// flat sides in.
				const float angle = 2.0f * glm::pi<float>() * float(side) / float(CYLINDER_SIDES);
				const float reach = 1.0f / std::cos(glm::pi<float>() / float(CYLINDER_SIDES));
				prism.push_back({std::cos(angle) * reach, -1.0f, std::sin(angle) * reach});
				prism.push_back({std::cos(angle) * reach, 1.0f, std::sin(angle) * reach});
			}
			Shapes = {BodyShapeRowOf(cube), HullRow(prism)};
			MarkDirty(DirtyShapes, 0);
			MarkDirty(DirtyShapes, 1);
		}

		if (obstacles.Revision != Revision) {
			Revision = obstacles.Revision;
			ENGINE_DELTA("render.bodies.world.match");
			std::vector<ecs::Entity> sources;
			if (Sources != nullptr) sources = *Sources;
			bool renamed = Sources == nullptr;
			std::vector<Held> next;
			next.reserve(obstacles.Rows.size());
			auto held = Rows.begin();
			const auto drop = [&](Held &gone) {
				Wakes.push_back(gone.Box);
				if (gone.Slot != ~0u) {
					geometry.RemoveInstance(gone.Slot);
					if (gone.Slot < Colliders.size()) {
						Colliders[gone.Slot].Info[0] = BODY_COLLIDER_NONE;
						MarkDirty(DirtyColliders, gone.Slot);
					}
				}
				if (gone.Mesh != nullptr) {
					auto mesh = Meshes.find(gone.Mesh);
					if (mesh != Meshes.end() && --mesh->second.Users == 0) {
						if (mesh->second.Slot != NO_GEOMETRY) geometry.RemoveMesh(mesh->second.Slot);
						Meshes.erase(mesh);
					}
				}
				if (gone.Shape != nullptr) {
					auto shape = HeldShapes.find(gone.Shape);
					if (shape != HeldShapes.end() && --shape->second.Users == 0) {
						if (shape->second.Row >= FIRST_HULL_SHAPE) FreeShapes.push_back(shape->second.Row);
						HeldShapes.erase(shape);
					}
				}
			};
			for (const GpuBodyObstacle &row : obstacles.Rows) {
				while (held != Rows.end() && held->Row.Before(row))
					drop(*held++);
				const bool found = held != Rows.end() && !row.Before(held->Row);
				Held now;
				if (found) {
					now = std::move(*held++);
					if (SameRow(now.Row, row)) {
						const bool moving = now.Row.Linear != row.Linear || now.Row.Angular != row.Angular ||
											now.Row.Friction != row.Friction ||
											now.Row.Restitution != row.Restitution ||
											now.Row.Layer != row.Layer;
						now.Row = row;
						if (moving && now.Slot != ~0u) Write(now);
						next.push_back(std::move(now));
						continue;
					}
					Wakes.push_back(now.Box);
					// The shape behind it changed: start it again.
					if (now.Row.Geometry != row.Geometry || now.Row.Shape != row.Shape) {
						drop(now);
						now = {};
					}
				}
				now.Row = row;
				const core::AABB local = LocalBox(row);
				now.Box = WorldBox(row.Frame, local);
				Wakes.push_back(now.Box);
				GeometryInstance placed;
				placed.Mask = ray_mask::COLLIDES;
				if (row.Shape == scene::ShapeKind::Mesh) {
					if (now.Mesh == nullptr) {
						now.Mesh = row.Geometry.get();
						HeldMesh &mesh = Meshes[now.Mesh];
						if (mesh.Users++ == 0) {
							GeometryMesh shape;
							shape.Positions.reserve(row.Geometry->Points.size());
							for (const core::Vector3 &point : row.Geometry->Points)
								shape.Positions.push_back(Glm(point));
							shape.Indices = row.Geometry->Indices;
							shape.Runs = BodyEdgeBits(shape.Positions, shape.Indices);
							mesh.Source = row.Geometry;
							mesh.Slot = geometry.AddMesh(std::move(shape));
						}
					}
					placed.Mesh = Meshes[now.Mesh].Slot;
					placed.Frame = row.Frame;
				} else {
					if (row.Shape == scene::ShapeKind::Hull && now.Shape == nullptr) {
						now.Shape = row.Geometry.get();
						ShapeOf(row);
					}
					placed.Mesh = Cube;
					const core::Vector3 centre = (local.Minimum + local.Maximum) * 0.5f;
					const core::Vector3 half = (local.Maximum - local.Minimum) * 0.5f;
					placed.Frame = core::CFrame(row.Frame.PointToWorldSpace(centre), row.Frame.Rotation());
					placed.Scale = glm::max(Glm(half), glm::vec3(1e-4f));
				}
				if (placed.Mesh == NO_GEOMETRY) {
					next.push_back(std::move(now));
					continue;
				}
				if (now.Slot == ~0u)
					now.Slot = geometry.AddInstance(placed);
				else
					geometry.SetInstance(now.Slot, placed);
				if (now.Slot != ~0u) {
					Write(now);
					if (now.Slot >= sources.size()) sources.resize(now.Slot + 1, ecs::NULL_ENTITY);
					renamed = renamed || sources[now.Slot] != row.Source;
					sources[now.Slot] = row.Source;
				}
				next.push_back(std::move(now));
			}
			while (held != Rows.end())
				drop(*held++);
			Rows = std::move(next);
			if (renamed) Sources = std::make_shared<const std::vector<ecs::Entity>>(std::move(sources));
		}
		geometry.Update(GeometryBudget{});

		Count = uint32_t(Rows.size());
		Fastest = 0.0f;
		for (const Held &held : Rows) {
			const float reach = glm::length(held.Box.High - held.Box.Low) * 0.5f;
			Fastest = std::max(Fastest, held.Row.Linear.Magnitude() + held.Row.Angular.Magnitude() * reach);
		}

		SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(state.Device);
		if (command == nullptr) return false;
		SubmissionRange timing(state.Device, command, "gpu body colliders");
		const bool lent = Lend(state, command);
		timing.End();
		return SDL_SubmitGPUCommandBuffer(command) && lent;
	}

	bool BodyWorld::Lend(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command) {
		RayScene *const scene = Scene(state, World, false);
		if (scene == nullptr) return false;
		scene->Lends = true;
		if (!scene->Upload(state, command) || !Send(state, command)) return false;
		const std::array<SDL_GPUBuffer *, 4> trees = scene->TreeBuffers();
		Buffers = {trees[0], trees[1], trees[2], trees[3], ColliderBuffer, ShapeBuffer};
		return std::ranges::none_of(Buffers, [](SDL_GPUBuffer *buffer) { return buffer == nullptr; });
	}

	bool BodyWorld::Send(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command) {
		struct Part {
			SDL_GPUBuffer *Buffer;
			const std::byte *Bytes;
			uint32_t Offset, Size;
		};
		std::vector<Part> parts;
		const auto send = [&](SDL_GPUBuffer *&buffer,
							  uint32_t &capacity,
							  const void *rows,
							  uint32_t rowSize,
							  uint32_t count,
							  std::vector<std::pair<uint32_t, uint32_t>> &dirty) {
			const uint32_t wanted = std::max(count, 1u);
			if (buffer == nullptr || capacity < wanted) {
				const uint32_t grown = std::max(wanted + wanted / 2, 64u);
				SDL_GPUBufferCreateInfo info{};
				info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
				info.size = grown * rowSize;
				SDL_GPUBuffer *made = gpu::CreateBuffer(state.Device, &info);
				if (made == nullptr) return false;
				if (buffer != nullptr) gpu::ReleaseBuffer(state.Device, buffer);
				buffer = made;
				capacity = grown;
				dirty = {{0, count}};
			}
			MergeRuns(dirty);
			for (const auto &[first, end] : dirty) {
				const uint32_t last = std::min(end, count);
				if (first < last)
					parts.push_back(
						{buffer,
						 static_cast<const std::byte *>(rows) + size_t(first) * rowSize,
						 first * rowSize,
						 (last - first) * rowSize}
					);
			}
			dirty.clear();
			return true;
		};
		if (!send(
				ColliderBuffer,
				ColliderCapacity,
				Colliders.data(),
				sizeof(BodyCollider),
				uint32_t(Colliders.size()),
				DirtyColliders
			) ||
			!send(
				ShapeBuffer,
				ShapeCapacity,
				Shapes.data(),
				sizeof(BodyShapeRow),
				uint32_t(Shapes.size()),
				DirtyShapes
			)) {
			ENGINE_WARN("device bodies: no room for the world's colliders");
			return false;
		}
		if (parts.empty()) return true;
		uint32_t total = 0;
		for (const Part &part : parts)
			total += part.Size;
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		info.size = total;
		SDL_GPUTransferBuffer *const staging = gpu::CreateTransferBuffer(state.Device, &info);
		auto *const mapped =
			staging != nullptr
				? static_cast<std::byte *>(SDL_MapGPUTransferBuffer(state.Device, staging, false))
				: nullptr;
		if (mapped == nullptr) {
			if (staging != nullptr) gpu::ReleaseTransferBuffer(state.Device, staging);
			return false;
		}
		uint32_t at = 0;
		for (const Part &part : parts) {
			std::memcpy(mapped + at, part.Bytes, part.Size);
			at += part.Size;
		}
		SDL_UnmapGPUTransferBuffer(state.Device, staging);
		SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
		at = 0;
		for (const Part &part : parts) {
			const SDL_GPUTransferBufferLocation from{staging, at};
			const SDL_GPUBufferRegion to{part.Buffer, part.Offset, part.Size};
			gpu::UploadBuffer(copy, &from, &to, false, "device bodies");
			at += part.Size;
		}
		SDL_EndGPUCopyPass(copy);
		gpu::ReleaseTransferBuffer(state.Device, staging);
		return true;
	}

	void BodyWorld::Release(RendererAccess::Impl &state) {
		if (RayScene *const scene = Scene(state, World, false)) {
			for (const Held &held : Rows)
				if (held.Slot != ~0u) scene->Geometry.RemoveInstance(held.Slot);
			for (const auto &[source, mesh] : Meshes)
				if (mesh.Slot != NO_GEOMETRY) scene->Geometry.RemoveMesh(mesh.Slot);
			if (Cube != ~0u) scene->Geometry.RemoveMesh(Cube);
		}
		Rows.clear();
		Meshes.clear();
		HeldShapes.clear();
		for (SDL_GPUBuffer *buffer : {ColliderBuffer, ShapeBuffer})
			if (buffer != nullptr) gpu::ReleaseBuffer(state.Device, buffer);
		ColliderBuffer = ShapeBuffer = nullptr;
		ColliderCapacity = ShapeCapacity = 0;
		Buffers = {};
	}
}
