#include "resources/EditableConversions.hpp"
#include "resources/MeshDerived.hpp"

#include <engine/assets/Mesh.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/Particles.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/resources/EditableMeshes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/content/MeshCatalogue.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/scene/meshes/MorphTargets.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <memory>
#include <span>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace engine::render {
	namespace {
		// The streams `mesh.StreamChanges` names, over its vertex range, read where they
		// lie. False when they cannot patch the resident copy, or one is not finite: that
		// is left to the rebuild, which refuses it and says so.
		bool PatchOf(
			const engine::scene::EditableMesh &mesh,
			const engine::scene::EditableMeshFit *fit,
			MeshVertexPatch &patch
		) {
			using engine::scene::EditableStreamBit;
			using engine::scene::EditableVertexStream;
			const engine::scene::EditableStreamChanges &changes = mesh.StreamChanges;
			if (changes.End > mesh.Positions.size() || changes.First > changes.End) return false;
			const size_t first = changes.First;
			const size_t count = changes.End - changes.First;
			const auto floats = [&]<class T>(const std::vector<T> &from) {
				static_assert(sizeof(T) % sizeof(float) == 0 && alignof(T) == alignof(float));
				return std::span(
					reinterpret_cast<const float *>(from.data() + first), count * (sizeof(T) / sizeof(float))
				);
			};
			// A number less itself is zero unless it is not finite. Eight sums at a time.
			const auto finite = [](std::span<const float> values) {
				std::array<float, 8> sums{};
				const size_t whole = values.size() / sums.size() * sums.size();
				const float *const from = values.data();
				for (size_t at = 0; at < whole; at += sums.size())
					for (size_t lane = 0; lane < sums.size(); ++lane)
						sums[lane] += from[at + lane] - from[at + lane];
				for (size_t at = whole; at < values.size(); ++at)
					sums[0] += from[at] - from[at];
				return std::ranges::all_of(sums, [](float sum) { return sum == 0.0f; });
			};
			patch.First = static_cast<uint32_t>(first);
			patch.Count = static_cast<uint32_t>(count);
			if (fit) patch.Fit = std::pair(fit->Minimum, fit->Maximum);
			if (changes.Streams & EditableStreamBit(EditableVertexStream::Position))
				patch.Positions = floats(mesh.Positions.Read());
			if (changes.Streams & EditableStreamBit(EditableVertexStream::Normal))
				patch.Normals = floats(mesh.Normals.Read());
			if (changes.Streams & EditableStreamBit(EditableVertexStream::UV))
				patch.TexCoords = floats(mesh.UVs.Read());
			for (size_t channel = 0; channel < mesh.Attributes.size(); channel++) {
				const auto stream = static_cast<EditableVertexStream>(
					static_cast<uint8_t>(EditableVertexStream::Attribute0) + channel
				);
				if ((changes.Streams & EditableStreamBit(stream)) == 0) continue;
				if (mesh.Attributes[channel].size() != mesh.Positions.size()) return false;
				patch.Attributes[channel] = floats(mesh.Attributes[channel].Read());
			}
			return finite(patch.Positions) && finite(patch.Normals) && finite(patch.TexCoords);
		}

		// Calls `visit` with every mesh name a row of the world draws, the row's entity and
		// how many levels of detail further than the first one it is.
		template <class Visit> void EachDrawnMesh(engine::ecs::Store &store, Visit &&visit) {
			using engine::ecs::Entity;
			const auto levels = [&visit](Entity entity, const auto &meshes, int first) {
				for (const core::Name &mesh : meshes)
					visit(mesh, entity, first++);
			};
			store.Each<const engine::scene::Visual>([&](Entity entity, const engine::scene::Visual &row) {
				visit(row.Mesh, entity, 0);
			});
			store.Each<const engine::scene::LODAuto>([&](Entity entity, const engine::scene::LODAuto &row) {
				levels(entity, row.Meshes, 1);
				visit(row.Billboard, entity, engine::scene::LOD_LEVELS);
			});
			store.Each<const engine::scene::LODCustom>([&](Entity entity,
														   const engine::scene::LODCustom &row) {
				levels(entity, row.Meshes, 1);
				visit(row.Billboard, entity, engine::scene::LOD_LEVELS);
			});
			store.Each<const engine::scene::FoliageSpecies>([&](Entity entity,
																const engine::scene::FoliageSpecies &row) {
				levels(entity, row.Meshes, 0);
			});
			store.Each<const engine::effects::ParticleMesh>([&](Entity entity,
																const engine::effects::ParticleMesh &row) {
				visit(row.Mesh, entity, 0);
				visit(row.FarMesh, entity, 1);
			});
		}

		// How large a thing is over how far it is from the eye, squared. Plants and
		// particles have no box, and stand anywhere: they count as near.
		float ScreenSize(
			const engine::ecs::Store &store,
			engine::ecs::Entity entity,
			const std::optional<engine::core::Vector3> &eye
		) {
			constexpr float NEAR = 1.0f;
			const auto *bounds = store.Get<engine::scene::Bounds>(entity);
			if (bounds == nullptr) return NEAR;
			const engine::core::Vector3 half = bounds->HalfExtent;
			const float extent = half.X * half.X + half.Y * half.Y + half.Z * half.Z;
			const auto *transform = store.Get<engine::scene::Transform>(entity);
			if (!eye || transform == nullptr) return extent;
			const engine::core::Vector3 away = transform->Frame.Position - *eye;
			const float distance = away.X * away.X + away.Y * away.Y + away.Z * away.Z;
			return extent / std::max(distance, 0.01f);
		}

		// Changes whenever a row `EachDrawnMesh` reads does. Never zero.
		uint64_t DrawnMeshesVersion(engine::ecs::Store &store) {
			uint64_t version = 1;
			const auto fold = [&]<class Row>(std::type_identity<Row>) {
				store.Observe<Row>();
				version = engine::scene::MixSignature(version, store.ComponentChangeVersion<Row>());
				version = engine::scene::MixSignature(version, store.ComponentMembershipVersion<Row>());
			};
			fold(std::type_identity<engine::scene::Visual>{});
			fold(std::type_identity<engine::scene::LODAuto>{});
			fold(std::type_identity<engine::scene::LODCustom>{});
			fold(std::type_identity<engine::scene::FoliageSpecies>{});
			fold(std::type_identity<engine::effects::ParticleMesh>{});
			return version == 0 ? 1 : version;
		}
	}

	void EditableMeshUploader::ReleaseGone(
		UploadScope &scope, engine::ecs::Store &store, Renderer &renderer, size_t live
	) {
		// The rows are watched only for a mesh that is gone and still drawn, which few
		// worlds ever have: watching moves every row there is once.
		if (!scope.Gone.empty() && (scope.Naming == 0 || scope.Naming != DrawnMeshesVersion(store))) {
			std::unordered_set<uint32_t> spare;
			for (const auto &[entity, name] : scope.Gone)
				spare.insert(name.Id());
			EachDrawnMesh(store, [&](core::Name name, engine::ecs::Entity, int) { spare.erase(name.Id()); });
			std::erase_if(scope.Gone, [&](const auto &gone) {
				if (!spare.contains(gone.second.Id())) return false;
				// Two worlds of one owner that count their entities alike share the mesh.
				if (std::ranges::none_of(Scopes, [&](const UploadScope &other) {
						return &other != &scope && other.Owner == scope.Owner &&
							   other.Revisions.contains(gone.first);
					})) {
					(void)renderer.DropMesh(gone.second, scope.Owner);
					(void)scene::ForgetMesh(store, gone.second);
				}
				return true;
			});
			scope.Naming = scope.Gone.empty() ? 0 : DrawnMeshesVersion(store);
		}
		if (live == scope.Revisions.size()) return;
		// Not before the next refresh: this frame's view may be collected already.
		std::erase_if(scope.Revisions, [&](const auto &held) {
			if (store.Get<engine::scene::EditableMesh>(engine::ecs::Entity(held.first)) != nullptr)
				return false;
			scope.Gone.emplace_back(held.first, held.second.Name);
			scope.Naming = 0;
			return true;
		});
	}

	EditableMeshUploader::EditableMeshUploader() : Conversions(std::make_unique<EditableConversions>()) {}
	EditableMeshUploader::~EditableMeshUploader() = default;
	EditableMeshUploader::EditableMeshUploader(EditableMeshUploader &&) noexcept = default;
	EditableMeshUploader &EditableMeshUploader::operator=(EditableMeshUploader &&) noexcept = default;

	size_t EditableMeshUploader::Converted() const {
		return Conversions->Made();
	}

	size_t EditableMeshUploader::Waiting() const {
		size_t waiting = 0;
		for (const UploadScope &scope : Scopes)
			waiting += scope.Queue.size();
		return waiting;
	}

	EditableMeshUploader::UploadScope &EditableMeshUploader::ScopeOf(uint64_t world, core::Name owner) {
		const auto found = std::ranges::find_if(Scopes, [&](const UploadScope &scope) {
			return scope.World == world && scope.Owner == owner;
		});
		if (found != Scopes.end()) return *found;
		UploadScope &scope = Scopes.emplace_back();
		scope.World = world;
		scope.Owner = owner;
		return scope;
	}

	size_t EditableMeshUploader::Refresh(
		engine::ecs::Store &store,
		engine::render::Renderer &renderer,
		core::Name owner,
		const EditableMeshPacing *pacing
	) {
		UploadScope &scope = ScopeOf(store.Identity(), owner);
		++scope.Refreshes;
		LookedAt = 0;
		const auto epochs = [&] {
			return std::array<uint64_t, 3>{
				store.ComponentChangeVersion<engine::scene::EditableMesh>(),
				store.ComponentMembershipVersion<engine::scene::EditableMesh>(),
				scope.Hidden ? store.ComponentChangeVersion<engine::scene::Visual>() : 1,
			};
		};
		const std::array<uint64_t, 3> before = epochs();
		const size_t held = scope.Revisions.size();
		size_t live = held;
		size_t uploaded = 0;
		if (before != scope.Settled || std::ranges::find(before, 0u) != before.end()) {
			const uint64_t shown = store.ComponentChangeVersion<engine::scene::Visual>();
			uploaded += Walk(scope, store, renderer, live);
			scope.Settled = {before[0], before[1], scope.Hidden ? shown : 1};
		}
		Conversions->Poll();
		if (!scope.Queue.empty())
			uploaded += pacing != nullptr ? DrainPaced(scope, store, renderer, *pacing)
										  : DrainAll(scope, store, renderer);
		// Those added just now are not among the ones held before.
		ReleaseGone(scope, store, renderer, live + (scope.Revisions.size() - held));
		return uploaded + Lods.Refresh(store, renderer, owner);
	}

	size_t EditableMeshUploader::Walk(
		UploadScope &scope, engine::ecs::Store &store, Renderer &renderer, size_t &live
	) {
		live = 0;
		scope.Hidden = false;
		size_t uploaded = 0;
		size_t gone = scope.Queue.size();
		const auto unqueue = [&](uint64_t entity) {
			const auto queued = scope.Queue.find(entity);
			if (queued == scope.Queue.end()) return;
			scope.QueuedNames.erase(queued->second.Name.Id());
			scope.Queue.erase(queued);
			--gone;
		};
		const auto enqueue = [&](engine::ecs::Entity entity, const engine::scene::EditableMesh &mesh) {
			const auto [queued, added] = scope.Queue.try_emplace(entity.Id);
			Pending &waiting = queued->second;
			if (added) {
				waiting.Name = engine::scene::EditableMeshContentName(store, entity);
				scope.QueuedNames[waiting.Name.Id()] = entity.Id;
			} else {
				--gone;
				if (waiting.Mesh == mesh.Revision && waiting.Packing == mesh.Packing.Revision) return;
			}
			waiting.Mesh = mesh.Revision;
			waiting.Packing = mesh.Packing.Revision;
			waiting.Since = scope.Refreshes;
			waiting.RetryAt = 0;
			waiting.Backoff = 0;
		};
		std::vector<Moved> moved;
		store.Each<const engine::scene::EditableMesh>([&](engine::ecs::Entity entity,
														  const engine::scene::EditableMesh &mesh) {
			++LookedAt;
			// A split collision cell is a piece of its owner's mesh for physics
			// only: positions and indices, never drawn.
			if (store.Has<engine::scene::SplitCollisionCell>(entity)) return;
			const auto found = scope.Revisions.find(entity.Id);
			if (found != scope.Revisions.end()) ++live;
			// Smooth ground is drawn from its own chunks, and these only stop things. A
			// table that took them would grow for as long as somebody travels.
			if (store.Has<engine::scene::TerrainChunk>(entity)) {
				const auto *visual = store.Get<engine::scene::Visual>(entity);
				if (visual != nullptr && !visual->Visible) {
					scope.Hidden = true;
					unqueue(entity.Id);
					return;
				}
			}
			// The steady state: an integer compare, for `ShaderLibrary::Refresh`'s exact
			// reason. And the short way, for a mesh whose numbers moved and nothing else.
			if (found != scope.Revisions.end()) {
				if (found->second.Mesh == mesh.Revision && found->second.Packing == mesh.Packing.Revision) {
					unqueue(entity.Id);
					return;
				}
				if (MayPatch(found->second, mesh)) {
					moved.push_back({entity, &mesh, &found->second});
					return;
				}
			}
			enqueue(entity, mesh);
		});
		uploaded += Patch(scope, store, renderer, moved);
		for (const Moved &one : moved)
			if (one.Done)
				unqueue(one.Entity.Id);
			else
				enqueue(one.Entity, *one.Mesh);
		// What was queued and not met has lost its mesh.
		if (gone != 0)
			std::erase_if(scope.Queue, [&](const auto &queued) {
				if (store.Get<engine::scene::EditableMesh>(engine::ecs::Entity(queued.first)) != nullptr)
					return false;
				scope.QueuedNames.erase(queued.second.Name.Id());
				return true;
			});
		return uploaded;
	}

	bool EditableMeshUploader::MayPatch(
		const UploadScope::Revision &resident, const engine::scene::EditableMesh &mesh
	) {
		return resident.Patchable && resident.Packing == mesh.Packing.Revision && !mesh.Packing.Enabled() &&
			   mesh.StreamChanges.Covers(resident.Mesh, mesh.Revision);
	}

	// Brings resident copies up to date by their vertex streams alone. One that is not
	// `Done` after it has to be converted.
	//
	// @return How many meshes went to the renderer.
	size_t EditableMeshUploader::Patch(
		UploadScope &scope, engine::ecs::Store &store, Renderer &renderer, std::span<Moved> moved
	) {
		if (moved.empty()) return 0;
		std::vector<MeshPatchOrder> orders;
		std::vector<size_t> of;
		orders.reserve(moved.size());
		of.reserve(moved.size());
		for (size_t at = 0; at < moved.size(); ++at) {
			MeshPatchOrder order;
			order.Name = moved[at].Resident->Name;
			if (!PatchOf(
					*moved[at].Mesh, store.Get<engine::scene::EditableMeshFit>(moved[at].Entity), order.Patch
				))
				continue;
			orders.push_back(std::move(order));
			of.push_back(at);
		}
		size_t uploaded = renderer.PatchMeshes(orders, scope.Owner);
		for (size_t at = 0; at < orders.size(); ++at) {
			if (!orders[at].Done) continue;
			Moved &one = moved[of[at]];
			one.Done = true;
			one.Resident->Mesh = one.Mesh->Revision;
			size_t levels = 0;
			const auto *fit = store.Get<engine::scene::EditableMeshFit>(one.Entity);
			if (Lods.FollowSource(store, renderer, one.Resident->Name, *one.Mesh, fit, scope.Owner, levels))
				uploaded += levels;
			else
				// A level that cannot follow is rebuilt from the patched mesh.
				Lods.OfferSource(store, one.Resident->Name, nullptr, *one.Mesh, scope.Owner);
		}
		return uploaded;
	}

	size_t EditableMeshUploader::Commit(
		UploadScope &scope, engine::ecs::Store &store, Renderer &renderer, uint64_t id
	) {
		const auto queued = scope.Queue.find(id);
		Pending &waiting = queued->second;
		const engine::ecs::Entity entity(id);
		const auto drop = [&] {
			scope.QueuedNames.erase(waiting.Name.Id());
			scope.Queue.erase(queued);
		};
		const auto later = [&] {
			constexpr uint32_t LONGEST = 64;
			waiting.Backoff = std::clamp(waiting.Backoff * 2, 1u, LONGEST);
			waiting.RetryAt = scope.Refreshes + waiting.Backoff;
		};
		const auto *mesh = store.Get<engine::scene::EditableMesh>(entity);
		if (mesh == nullptr) {
			drop();
			return 0;
		}
		if (waiting.Work->Finished.Failed()) {
			waiting.Work.reset();
			later();
			return 0;
		}
		const std::shared_ptr<const ConvertedMesh> made = waiting.Work->Finished.Value();
		const auto known = scope.Revisions.find(id);
		UploadScope::Revision revision{
			.Mesh = waiting.WorkMesh, .Packing = waiting.WorkPacking, .Name = waiting.Name
		};
		size_t uploaded = 0;
		if (!made->Valid) {
			// An author mid-edit - vertices added, no triangle yet - is the ordinary state
			// right after `Instance.new("EditableMesh")` and must not be reported as a
			// failure. Remembering the revision is important: otherwise an unchanged
			// half-built mesh pays the full conversion every presented frame. The next edit
			// advances the revision and retries it.
			//
			// One that has its triangles is not half-built: it is said once, until an edit
			// mends it, since an animated mesh has a revision a frame.
			revision.Refused = !made->Refusal.empty();
			if (revision.Refused && (known == scope.Revisions.end() || !known->second.Refused)) {
				const engine::ecs::Entity parent = store.ParentOf(entity);
				ENGINE_WARN(
					"mesh '{}' in '{}' is not drawn: {}",
					store.InstanceNameOf(entity).Text(),
					parent == engine::ecs::NULL_ENTITY ? std::string_view("nothing")
													   : store.InstanceNameOf(parent).Text(),
					made->Refusal
				);
			}
			if (known != scope.Revisions.end()) revision.Vertices = known->second.Vertices;
		} else {
			const bool accepted =
				made->UsesPacked
					? renderer.AddPackedMesh(waiting.Name, made->Packed, scope.Owner)
					: AddDerivedMesh(renderer, waiting.Name, *made->Built, made->Derived, scope.Owner);
			if (!accepted) {
				// The next offer is of the mesh as it is then.
				if (mesh->Revision != waiting.WorkMesh || mesh->Packing.Revision != waiting.WorkPacking)
					waiting.Work.reset();
				later();
				return 0;
			}
			revision.Patchable = !waiting.Work->Source.Mesh.Packing.Enabled();
			revision.Vertices = made->Built->Vertices.size();
			++uploaded;
			Lods.OfferSource(store, waiting.Name, made->Built, waiting.Work->Source.Mesh, scope.Owner);
		}
		scope.Revisions[id] = revision;
		waiting.Work.reset();
		waiting.RetryAt = 0;
		waiting.Backoff = 0;
		// Edited while it was converted: what only moved is patched at once, and the rest
		// stays in the queue.
		if (mesh->Revision == revision.Mesh && mesh->Packing.Revision == revision.Packing) {
			drop();
			return uploaded;
		}
		UploadScope::Revision &resident = scope.Revisions.at(id);
		if (!MayPatch(resident, *mesh)) return uploaded;
		Moved again{entity, mesh, &resident};
		uploaded += Patch(scope, store, renderer, std::span(&again, 1));
		if (again.Done) drop();
		return uploaded;
	}

	size_t EditableMeshUploader::DrainAll(UploadScope &scope, engine::ecs::Store &store, Renderer &renderer) {
		// So many are converted before they go in that every core has work, and so few that
		// a world of ten thousand meshes is not held twice.
		constexpr size_t TOGETHER = 64;
		std::vector<uint64_t> entities;
		for (const auto &[entity, waiting] : scope.Queue)
			if (waiting.RetryAt <= scope.Refreshes) entities.push_back(entity);
		std::ranges::sort(entities);
		size_t uploaded = 0;
		std::vector<std::shared_ptr<EditableConversion>> batch;
		for (size_t first = 0; first < entities.size(); first += TOGETHER) {
			const std::span<const uint64_t> part =
				std::span(entities).subspan(first, std::min(TOGETHER, entities.size() - first));
			batch.clear();
			for (const uint64_t id : part) {
				Pending &waiting = scope.Queue.at(id);
				const engine::ecs::Entity entity(id);
				const auto *mesh = store.Get<engine::scene::EditableMesh>(entity);
				if (mesh == nullptr) continue;
				if (waiting.Work == nullptr || waiting.WorkMesh != mesh->Revision ||
					waiting.WorkPacking != mesh->Packing.Revision) {
					waiting.Work = Conversions->Want(EditableSourceOf(store, entity, *mesh));
					waiting.WorkMesh = mesh->Revision;
					waiting.WorkPacking = mesh->Packing.Revision;
				}
				batch.push_back(waiting.Work);
			}
			{
				ENGINE_PROFILE_CAT("editable mesh convert", core::ProfileCategory::Assets);
				Conversions->Finish(batch);
			}
			ENGINE_PROFILE_CAT("editable mesh add", core::ProfileCategory::Assets);
			for (const uint64_t id : part)
				uploaded += Commit(scope, store, renderer, id);
		}
		return uploaded;
	}

	void EditableMeshUploader::MeasureDrawn(
		UploadScope &scope, engine::ecs::Store &store, const std::optional<core::Vector3> &eye
	) {
		// A look reads every drawn row, so a world of a hundred thousand is looked at once
		// in a dozen refreshes.
		constexpr size_t ROWS_A_REFRESH = 8192;
		constexpr uint64_t LONGEST = 16;
		const uint64_t pause =
			std::min<uint64_t>(store.CountMatching<engine::scene::Visual>() / ROWS_A_REFRESH, LONGEST);
		if (scope.Measured != 0 && scope.Refreshes - scope.Measured <= pause) return;
		ENGINE_PROFILE_CAT("editable mesh use", core::ProfileCategory::Assets);
		ENGINE_DELTA("render.meshes.editable.measure");
		scope.Measured = scope.Refreshes;
		EachDrawnMesh(store, [&](core::Name name, engine::ecs::Entity entity, int level) {
			const auto named = scope.QueuedNames.find(name.Id());
			if (named == scope.QueuedNames.end()) return;
			Pending &waiting = scope.Queue.at(named->second);
			// A coarse level is on the screen when the thing is far.
			const float size = ScreenSize(store, entity, eye) / static_cast<float>((1 + level) * (1 + level));
			waiting.Size = waiting.Drawn == scope.Measured ? std::max(waiting.Size, size) : size;
			waiting.Drawn = scope.Measured;
		});
	}

	size_t EditableMeshUploader::DrainPaced(
		UploadScope &scope, engine::ecs::Store &store, Renderer &renderer, const EditableMeshPacing &pacing
	) {
		// What nothing is known to draw goes in once it stood still so long. A mesh that a
		// script rewrites for an image graph never does.
		constexpr uint64_t RESTED = 60;
		// What may be under way together, however few the meshes are.
		constexpr size_t VERTICES_UNDER_WAY = size_t{1} << 20;
		MeasureDrawn(scope, store, pacing.Eye);

		struct Candidate {
			uint64_t Entity = 0;
			// Below zero for one that nothing draws.
			float Size = 0.0f;
		};
		std::vector<Candidate> candidates;
		size_t under = 0;
		size_t vertices = 0;
		for (const auto &[entity, waiting] : scope.Queue) {
			if (waiting.Work != nullptr) {
				++under;
				vertices += waiting.Work->Source.Mesh.Positions.size();
			}
			if (waiting.RetryAt > scope.Refreshes) continue;
			const bool drawn = waiting.Drawn != 0 && waiting.Drawn == scope.Measured;
			if (!drawn && waiting.Work == nullptr && scope.Refreshes - waiting.Since < RESTED) continue;
			candidates.push_back({entity, drawn ? waiting.Size : -1.0f});
		}
		std::ranges::sort(candidates, [](const Candidate &left, const Candidate &right) {
			return left.Size != right.Size ? left.Size > right.Size : left.Entity < right.Entity;
		});
		const auto want = [&](uint64_t id, Pending &waiting, const engine::scene::EditableMesh &mesh) {
			waiting.Work = Conversions->Want(EditableSourceOf(store, engine::ecs::Entity(id), mesh));
			waiting.WorkMesh = mesh.Revision;
			waiting.WorkPacking = mesh.Packing.Revision;
		};

		// An edit of what is on the screen shows in this frame while it is small.
		std::vector<std::shared_ptr<EditableConversion>> edits;
		std::vector<uint64_t> edited;
		size_t left = pacing.EditVertices;
		for (const Candidate &candidate : candidates) {
			if (candidate.Size < 0.0f || left == 0) break;
			Pending &waiting = scope.Queue.at(candidate.Entity);
			const auto resident = scope.Revisions.find(candidate.Entity);
			if (waiting.Work != nullptr || resident == scope.Revisions.end() ||
				resident->second.Vertices == 0)
				continue;
			const auto *mesh = store.Get<engine::scene::EditableMesh>(engine::ecs::Entity(candidate.Entity));
			// One that grew a lot is a new mesh under an old name, and waits as those do.
			if (mesh == nullptr || mesh->Positions.size() > left ||
				mesh->Positions.size() > 2 * resident->second.Vertices + 1024)
				continue;
			left -= mesh->Positions.size();
			want(candidate.Entity, waiting, *mesh);
			// The same bytes are under way for another world: no reason to wait for them.
			if (waiting.Work->Started && !waiting.Work->Finished.Ready()) {
				++under;
				vertices += mesh->Positions.size();
				continue;
			}
			edits.push_back(waiting.Work);
			edited.push_back(candidate.Entity);
		}
		size_t uploaded = 0;
		if (!edits.empty()) {
			ENGINE_PROFILE_CAT("editable mesh convert", core::ProfileCategory::Assets);
			Conversions->Finish(edits);
			for (const uint64_t entity : edited)
				uploaded += Commit(scope, store, renderer, entity);
		}

		{
			ENGINE_PROFILE_CAT("editable mesh add", core::ProfileCategory::Assets);
			const auto started = std::chrono::steady_clock::now();
			size_t bytes = 0;
			for (const Candidate &candidate : candidates) {
				const auto queued = scope.Queue.find(candidate.Entity);
				if (queued == scope.Queue.end() || queued->second.Work == nullptr ||
					queued->second.RetryAt > scope.Refreshes || !queued->second.Work->Finished.Ready())
					continue;
				const std::shared_ptr<EditableConversion> work = queued->second.Work;
				const size_t size = work->Finished.Failed() ? 0 : work->Finished.Value()->Bytes;
				if (bytes != 0 && (bytes + size > pacing.UploadBytes ||
								   std::chrono::steady_clock::now() - started > pacing.Time))
					break;
				bytes += std::max<size_t>(size, 1);
				--under;
				vertices -= work->Source.Mesh.Positions.size();
				const bool arrival = !scope.Revisions.contains(candidate.Entity);
				uploaded += Commit(scope, store, renderer, candidate.Entity);
				// An edited mesh is another one in a moment, so only arrivals are kept.
				if (arrival && pacing.KeptBytes != 0) Conversions->Keep(work, pacing.KeptBytes);
			}
		}

		for (const Candidate &candidate : candidates) {
			if (under >= pacing.Conversions || (under != 0 && vertices >= VERTICES_UNDER_WAY)) break;
			const auto queued = scope.Queue.find(candidate.Entity);
			if (queued == scope.Queue.end() || queued->second.Work != nullptr ||
				queued->second.RetryAt > scope.Refreshes)
				continue;
			const auto *mesh = store.Get<engine::scene::EditableMesh>(engine::ecs::Entity(candidate.Entity));
			if (mesh == nullptr) continue;
			want(candidate.Entity, queued->second, *mesh);
			Conversions->Start(queued->second.Work);
			++under;
			vertices += mesh->Positions.size();
		}
		return uploaded;
	}

	size_t EditableMeshUploader::RefreshLods(ecs::Store &store, Renderer &renderer, core::Name owner) {
		return Lods.Refresh(store, renderer, owner, false);
	}
	void EditableMeshUploader::ForgetWorld(uint64_t identity) {
		std::erase_if(Scopes, [identity](const UploadScope &scope) { return scope.World == identity; });
		Lods.ForgetWorld(identity);
	}

	void EditableMeshUploader::ForgetOwner(core::Name owner) {
		std::erase_if(Scopes, [owner](const UploadScope &scope) { return scope.Owner == owner; });
		Lods.ForgetOwner(owner);
	}

}
