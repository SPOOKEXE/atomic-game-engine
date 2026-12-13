#include <engine/collision/CompoundHull.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/editable/EditableMesh.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace engine::scene {

	namespace {
		// How much mesh the process keeps beside its compounds, in corners and
		// indices. Over it the oldest entry goes.
		constexpr size_t KEPT_ELEMENTS = 4'000'000;

		// The compounds already split from delivered meshes.
		//
		// A split is a pure function of the mesh, so an answer from here is the
		// same bytes a new split gives and which world asked first cannot change
		// a simulation. The mesh is kept whole and compared whole: a hash alone
		// would let one world's content choose another's collider.
		class SplitCache {
		  public:
			std::optional<collision::CompoundHull>
			Find(std::span<const core::Vector3> vertices, std::span<const uint32_t> indices) {
				const std::lock_guard lock(Guard);
				for (const Entry &entry : Entries) {
					if (std::ranges::equal(entry.Indices, indices) &&
						std::ranges::equal(entry.Vertices, vertices)) {
						return entry.Shape;
					}
				}
				return std::nullopt;
			}

			void Keep(
				std::span<const core::Vector3> vertices,
				std::span<const uint32_t> indices,
				const collision::CompoundHull &shape
			) {
				const size_t elements = vertices.size() + indices.size();
				if (elements > KEPT_ELEMENTS) return;
				const std::lock_guard lock(Guard);
				Elements += elements;
				Entries.push_back(
					Entry{{vertices.begin(), vertices.end()}, {indices.begin(), indices.end()}, shape}
				);
				while (Elements > KEPT_ELEMENTS) {
					Elements -= Entries.front().Vertices.size() + Entries.front().Indices.size();
					Entries.pop_front();
				}
			}

		  private:
			struct Entry {
				std::vector<core::Vector3> Vertices;
				std::vector<uint32_t> Indices;
				collision::CompoundHull Shape;
			};

			std::mutex Guard;
			std::deque<Entry> Entries;
			size_t Elements = 0;
		};

		SplitCache &Splits() {
			static SplitCache cache;
			return cache;
		}

		struct CompoundBuild {
			core::Name Name;
			std::span<const core::Vector3> Vertices;
			std::span<const uint32_t> Indices;
			// Delivered content is worth keeping; a mesh a script edits is not.
			bool Keep = false;
			collision::CompoundHull Shape{};
		};

		// The corners and triangles `name` stands for, or false while there are
		// none to split.
		bool SourceOf(
			const ecs::Store &store,
			const CollisionShapes &shapes,
			std::span<const uint64_t> deferred,
			CompoundBuild &build
		) {
			uint64_t instance = 0;
			if (!EditableMeshInstanceOf(build.Name, instance)) {
				const collision::TriangleMesh *mesh = shapes.FindMesh(build.Name);
				if (mesh == nullptr) return false;
				build.Vertices = mesh->Vertices;
				build.Indices = mesh->Indices;
				build.Keep = true;
				return true;
			}
			// Read from the instance: a large one bakes an empty soup and
			// collides through cells, which a compound does not need.
			if (std::ranges::binary_search(deferred, instance)) return false;
			const ecs::Entity entity{instance};
			const EditableMesh *mesh = store.Alive(entity) ? store.Get<EditableMesh>(entity) : nullptr;
			const EditableMeshCollision *ledger = store.Resource<EditableMeshCollision>();
			if (mesh == nullptr || ledger == nullptr) return false;
			const auto row =
				std::ranges::lower_bound(ledger->Rows, instance, {}, &EditableMeshCollision::Baked::Instance);
			if (row == ledger->Rows.end() || row->Instance != instance || row->Revision != mesh->Revision) {
				return false;
			}
			build.Vertices = mesh->Positions;
			build.Indices = mesh->Indices;
			return true;
		}
	}

	size_t RefreshCompoundShapes(ecs::Store &store, std::span<const uint64_t> deferred) {
		const CollisionShapes *held = CollisionShapesOf(store);
		if (held == nullptr) return 0;

		std::vector<core::Name> missing;
		store.Query<const Collider>().Without<OutsideWorld>().Each([&](ecs::Entity,
																	   const Collider &collider) {
			if (collider.Shape != ShapeKind::Compound || !collider.Geometry.IsValid()) return;
			if (!missing.empty() && missing.back() == collider.Geometry) return;
			if (held->FindCompound(collider.Geometry) == nullptr) missing.push_back(collider.Geometry);
		});
		if (missing.empty()) return 0;

		ENGINE_PROFILE_CAT("compound collision", core::ProfileCategory::Physics);

		// By text: the number behind a name depends on what this process
		// interned first, and the table is written in this order.
		std::ranges::sort(missing, {}, &core::Name::Text);
		missing.erase(std::unique(missing.begin(), missing.end()), missing.end());

		std::vector<CompoundBuild> builds;
		for (const core::Name name : missing) {
			CompoundBuild build{.Name = name};
			if (SourceOf(store, *held, deferred, build)) builds.push_back(std::move(build));
		}
		if (builds.empty()) return 0;

		// The store is only read until every worker has joined, so the spans
		// into it stay good.
		parallel::Jobs::For(
			builds.size(),
			1,
			[&builds](size_t begin, size_t end) {
				for (size_t index = begin; index < end; index++) {
					CompoundBuild &build = builds[index];
					if (build.Keep) {
						if (auto kept = Splits().Find(build.Vertices, build.Indices)) {
							build.Shape = std::move(*kept);
							continue;
						}
					}
					build.Shape = collision::BuildCompoundHull(build.Vertices, build.Indices);
					if (build.Keep) Splits().Keep(build.Vertices, build.Indices, build.Shape);
				}
			},
			2
		);

		CollisionShapes *shapes = store.ResourceMutable<CollisionShapes>();
		for (CompoundBuild &build : builds) {
			shapes->SetCompound(build.Name, std::move(build.Shape));
		}
		return builds.size();
	}
}
