#include "CompoundContact.hpp"
#include "PipelineInternals.hpp"
#include "RigidSolverState.hpp"
#include "WorkBudgetInternal.hpp"
#include "WorldResource.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Shapes.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/content/ShapedColliders.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace engine::physics {
	namespace {
		// Version 2 adds `RegionMetres`, the window turn and the region quota;
		// version 1 reads defaults.
		constexpr uint8_t SERIALIZER_VERSION = 2;
		const char *StageName(PhysicsWorkStage stage) {
			switch (stage) {
			case PhysicsWorkStage::None:
				return "none";
			case PhysicsWorkStage::Admission:
				return "admission";
			case PhysicsWorkStage::EditableMesh:
				return "editable mesh";
			case PhysicsWorkStage::Integration:
				return "integration";
			case PhysicsWorkStage::BroadphaseSync:
				return "broadphase sync";
			case PhysicsWorkStage::Broadphase:
				return "broadphase";
			case PhysicsWorkStage::Continuous:
				return "continuous collision";
			case PhysicsWorkStage::Narrowphase:
				return "narrowphase";
			case PhysicsWorkStage::Solver:
				return "solver";
			case PhysicsWorkStage::Welds:
				return "welds";
			}
			return "unknown";
		}
		core::Name BudgetName() {
			static const core::Name name{PHYSICS_WORK_BUDGET_COMPONENT};
			return name;
		}
		PhysicsWorkBudget *EnsureWorkBudget(ecs::Store &store) {
			if (auto *budget = PreparedWorkBudgetMutable(store)) return budget;
			// Older complete checkpoints have indexes and a clock but no work
			// resource. Explicit configuration and scheduled execution seed it.
			if (PreparedWorld(store) == nullptr) return nullptr;
			RegisterPhysicsWorkBudget();
			store.SetResource(PhysicsWorkBudget{});
			return PreparedWorkBudgetMutable(store);
		}
		auto LimitFields(PhysicsWorkLimits &limits) {
			return std::array{
				&limits.WorkPerTick,
				&limits.MovingBodies,
				&limits.Colliders,
				&limits.Joints,
				&limits.CopiedBodies,
				&limits.EditableMeshes,
				&limits.GeometryElements,
				&limits.GridEntries,
				&limits.RegionMetres
			};
		}
		void WriteBudgets(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *budgets = static_cast<const PhysicsWorkBudget *>(source);
			for (size_t index = 0; index < count; ++index) {
				auto limits = budgets[index].Limits;
				writer.WriteUInt8(SERIALIZER_VERSION);
				for (const auto *field : LimitFields(limits))
					writer.WriteUInt64(*field);
				writer.WriteUInt64(budgets[index].Tick);
				writer.WriteUInt64(budgets[index].Used);
				writer.WriteUInt64(budgets[index].GridEntriesUsed);
				writer.WriteBool(budgets[index].Blocked);
				writer.WriteBool(budgets[index].InProgress);
				writer.WriteUInt8(static_cast<uint8_t>(budgets[index].ExhaustedStage));
				writer.WriteUInt64(budgets[index].WindowTurn);
				writer.WriteUInt64(budgets[index].RegionQuota);
			}
		}
		void ReadBudgets(core::ByteReader &reader, void *destination, size_t count) {
			std::vector<PhysicsWorkBudget> decoded;
			constexpr size_t ENCODED_BYTES = 1 + 8 * 8 + 8 * 3 + 3;
			if (count > reader.Remaining() / ENCODED_BYTES) {
				reader.Fail();
				return;
			}
			decoded.reserve(count);
			for (size_t index = 0; index < count; ++index) {
				PhysicsWorkBudget budget;
				const uint8_t version = reader.ReadUInt8();
				if (version != 1 && version != SERIALIZER_VERSION) {
					reader.Fail();
					return;
				}
				// Version 1 predates `RegionMetres`, the last limit field.
				const auto fields = LimitFields(budget.Limits);
				for (size_t field = 0; field < fields.size() - (version == 1 ? 1 : 0); ++field)
					*fields[field] = reader.ReadUInt64();
				budget.Tick = reader.ReadUInt64();
				budget.Used = reader.ReadUInt64();
				budget.GridEntriesUsed = reader.ReadUInt64();
				const auto blocked = reader.ReadUInt8();
				const auto inProgress = reader.ReadUInt8();
				if (blocked > 1 || inProgress > 1) {
					reader.Fail();
					return;
				}
				budget.Blocked = blocked != 0;
				budget.InProgress = inProgress != 0;
				const auto stage = reader.ReadUInt8();
				if (reader.Failed() || stage > static_cast<uint8_t>(PhysicsWorkStage::Welds) ||
					(!budget.Blocked && stage != 0)) {
					reader.Fail();
					return;
				}
				budget.ExhaustedStage = static_cast<PhysicsWorkStage>(stage);
				if (version >= 2) {
					budget.WindowTurn = reader.ReadUInt64();
					budget.RegionQuota = reader.ReadUInt64();
				}
				if (reader.Failed()) return;
				if (budget.InProgress) {
					budget.Blocked = true;
					budget.InProgress = false;
					if (budget.ExhaustedStage == PhysicsWorkStage::None)
						budget.ExhaustedStage = PhysicsWorkStage::Admission;
				}
				decoded.push_back(budget);
			}
			std::copy(decoded.begin(), decoded.end(), static_cast<PhysicsWorkBudget *>(destination));
		}
	}

	void RegisterPhysicsWorkBudget() {
		ecs::Components::Register<PhysicsWorkBudget>(
			PHYSICS_WORK_BUDGET_COMPONENT, WriteBudgets, ReadBudgets
		);
	}
	const PhysicsWorkBudget *PhysicsWorkBudgetOf(const ecs::Store &store) {
		if (!ecs::Components::Find(BudgetName()).IsValid()) return nullptr;
		return store.Resource<PhysicsWorkBudget>();
	}
	PhysicsWorkBudget *PreparedWorkBudgetMutable(ecs::Store &store) {
		if (!ecs::Components::Find(BudgetName()).IsValid()) return nullptr;
		return store.ResourceMutable<PhysicsWorkBudget>();
	}
	void SetPhysicsWorkLimits(ecs::Store &store, const PhysicsWorkLimits &limits) {
		if (auto *budget = EnsureWorkBudget(store)) budget->Limits = limits;
	}
	bool PhysicsWorkActive(const ecs::Store &store) {
		const auto *budget = PhysicsWorkBudgetOf(store);
		return budget != nullptr && budget->InProgress;
	}
	[[noreturn]] void FailPhysicsWork(ecs::Store &store, PhysicsWorkStage stage, std::string_view limit) {
		PhysicsScope scope;
		scope.Budget = PreparedWorkBudgetMutable(store);
		FailPhysicsWork(scope, stage, limit);
	}
	[[noreturn]] void
	FailPhysicsWork(const PhysicsScope &scope, PhysicsWorkStage stage, std::string_view limit) {
		PhysicsWorkBudget *budget = scope.Budget;
		if (budget != nullptr) {
			if (!budget->Blocked) budget->ExhaustedStage = stage;
			budget->Blocked = true;
			budget->InProgress = false;
		}
		std::string failure =
			"physics work budget exhausted; recreate store or restore an earlier complete snapshot";
		if (budget != nullptr) {
			failure += "; stage=";
			failure += StageName(budget->ExhaustedStage);
			failure +=
				"; work=" + std::to_string(budget->Used) + "/" + std::to_string(budget->Limits.WorkPerTick);
			failure += "; grid entries=" + std::to_string(budget->GridEntriesUsed) + "/" +
					   std::to_string(budget->Limits.GridEntries);
			if (!limit.empty()) {
				failure += "; ";
				failure += limit;
			}
		} else {
			failure += "; stage=";
			failure += StageName(stage);
			failure += "; counters unavailable";
		}
		throw std::runtime_error(failure);
	}

	void ChargePhysicsWork(ecs::Store &store, PhysicsWorkStage stage, uint64_t units) {
		PhysicsScope scope;
		scope.Budget = PreparedWorkBudgetMutable(store);
		ChargePhysicsWork(scope, stage, units);
	}
	void ChargePhysicsWork(const PhysicsScope &scope, PhysicsWorkStage stage, uint64_t units) {
		PhysicsWorkBudget *budget = scope.Budget;
		if (budget == nullptr) return;
		if (budget->Blocked) FailPhysicsWork(scope, budget->ExhaustedStage);
		if (!budget->InProgress) return;
		if (budget->Used > budget->Limits.WorkPerTick || units > budget->Limits.WorkPerTick - budget->Used)
			FailPhysicsWork(scope, stage);
		budget->Used += units;
	}
	void AdmitPhysicsCount(
		ecs::Store &store, PhysicsWorkStage stage, uint64_t count, uint64_t maximum, std::string_view what
	) {
		ChargePhysicsWork(store, stage, 0);
		if (!PhysicsWorkActive(store)) return;
		if (count > maximum)
			FailPhysicsWork(
				store, stage, std::string(what) + "=" + std::to_string(count) + "/" + std::to_string(maximum)
			);
		// The rows are counted by the store and not walked, so a world is not
		// charged each tick for what only stands in it.
		ChargePhysicsWork(store, stage, count == 0 ? 0 : 1);
	}
	namespace {
		struct RegionHash {
			size_t operator()(const std::array<int64_t, 3> &region) const {
				uint64_t hash = static_cast<uint64_t>(region[0]) * 0x9E3779B97F4A7C15ull;
				hash ^= static_cast<uint64_t>(region[1]) * 0xC2B2AE3D27D4EB4Full + (hash << 6) + (hash >> 2);
				hash ^= static_cast<uint64_t>(region[2]) * 0x165667B19E3779F9ull + (hash << 6) + (hash >> 2);
				return static_cast<size_t>(hash);
			}
		};

		// What a body in a heap has been seen to cost a tick, in work units, with
		// something to spare.
		constexpr uint64_t WORK_PER_ACTIVE_BODY = 160;

		// Bits for the parked test over the sorted `Active`, unless the ids
		// spread past a few words per active body.
		void IndexActive(PhysicsWorkBudget &budget) {
			if (budget.Active.empty()) return;
			const uint64_t span = budget.Active.back() - budget.Active.front();
			const uint64_t words = span / 64 + 1;
			if (words > budget.Active.size() * 8 + 1024) return;
			budget.ActiveLow = budget.Active.front();
			budget.ActiveBits.assign(static_cast<size_t>(words), 0);
			for (const uint64_t id : budget.Active) {
				const uint64_t offset = id - budget.ActiveLow;
				budget.ActiveBits[offset / 64] |= uint64_t{1} << (offset % 64);
			}
		}

		// Chooses this tick's active moving bodies and returns how many. Each
		// region keeps at most its quota (the smaller of `MovingBodies` and
		// `RegionQuota`), a run in id order starting at `WindowTurn * quota`
		// modulo the region's count. Humanoid root bodies are always active.
		// A budget with `Only` set keeps those bodies and nothing else.
		uint64_t AdmitMovingWindow(ecs::Store &store, PhysicsWorkBudget &budget) {
			budget.Windowed = false;
			budget.Active.clear();
			budget.ActiveBits.clear();
			if (budget.RegionQuota == 0) budget.RegionQuota = INITIAL_REGION_QUOTA;
			uint64_t perRegion = std::min(budget.Limits.MovingBodies, budget.RegionQuota);
			if (perRegion == 0)
				FailPhysicsWork(store, PhysicsWorkStage::Admission, "moving bodies per region=0");
			if (!budget.Only.empty()) {
				budget.Windowed = true;
				budget.Active = budget.Only;
				IndexActive(budget);
				return budget.Active.size();
			}

			static thread_local std::vector<uint64_t> pinned;
			pinned.clear();
			store.Query<const scene::Humanoid>()
				.Without<scene::OutsideWorld, scene::PhysicsRootMember, scene::Suspended>()
				.Each([&](ecs::Entity row, const scene::Humanoid &humanoid) {
					const ecs::Entity body = humanoid.RootPart == ecs::NULL_ENTITY ? row : humanoid.RootPart;
					if (store.Has<scene::Motion>(body)) pinned.push_back(body.Id);
				});
			std::sort(pinned.begin(), pinned.end());

			// Bodies are bucketed by region through a small table rather than
			// sorted as a whole: a region within its quota keeps every body, so
			// only the ids of an over-quota region need sorting for its window.
			// Region order does not matter, `Active` is sorted afterwards.
			static thread_local std::vector<std::array<int64_t, 3>> regions;
			static thread_local std::vector<uint32_t> regionOf;
			static thread_local std::vector<uint64_t> ids;
			static thread_local std::vector<size_t> starts;
			static thread_local std::vector<uint64_t> grouped;
			regions.clear();
			regionOf.clear();
			ids.clear();
			std::unordered_map<std::array<int64_t, 3>, uint32_t, RegionHash> lookup;
			const float edge = static_cast<float>(std::max<uint64_t>(budget.Limits.RegionMetres, 1));
			// Bodies in storage are never integrated, so they take no quota. Those
			// in a resting cell take none either and are parked.
			budget.Windowed = store.Query<const scene::Motion, const scene::Suspended>().Count() != 0;
			store.Query<const scene::Motion, const scene::Transform>()
				.Without<scene::OutsideWorld, scene::PhysicsRootMember, scene::Suspended>()
				.Each([&](ecs::Entity entity, const scene::Motion &, const scene::Transform &transform) {
					const core::Vector3 &at = transform.Frame.Position;
					const auto cell = [edge](float value) {
						return std::isfinite(value) ? static_cast<int64_t>(std::floor(value / edge)) : 0;
					};
					const std::array<int64_t, 3> region{cell(at.X), cell(at.Y), cell(at.Z)};
					// Neighbouring rows are usually in the same region.
					if (regionOf.empty() || regions[regionOf.back()] != region) {
						const auto [found, added] =
							lookup.try_emplace(region, static_cast<uint32_t>(regions.size()));
						if (added) regions.push_back(region);
						regionOf.push_back(found->second);
					} else {
						regionOf.push_back(regionOf.back());
					}
					ids.push_back(entity.Id);
				});
			starts.assign(regions.size() + 1, 0);
			for (const uint32_t region : regionOf)
				starts[region + 1]++;
			for (size_t region = 0; region < regions.size(); region++)
				starts[region + 1] += starts[region];
			grouped.resize(ids.size());
			{
				std::vector<size_t> cursor(starts.begin(), starts.end() - 1);
				for (size_t at = 0; at < ids.size(); at++)
					grouped[cursor[regionOf[at]]++] = ids[at];
			}

			// The quota is each region's and learns from the tick before, and a world
			// may open with a thousand regions awake. What they simulate together is
			// kept to what a tick can pay for.
			const uint64_t affordable = std::max<uint64_t>(
				{budget.Limits.WorkPerTick / WORK_PER_ACTIVE_BODY, INITIAL_REGION_QUOTA, regions.size()}
			);
			const auto simulated = [&](uint64_t quota) {
				uint64_t total = 0;
				for (size_t region = 0; region < regions.size(); region++)
					total += std::min<uint64_t>(starts[region + 1] - starts[region], quota);
				return total;
			};
			if (simulated(perRegion) > affordable) {
				// The largest quota that keeps to it. One body a region always does.
				uint64_t fits = 1;
				uint64_t over = std::min<uint64_t>(perRegion, ids.size());
				while (over - fits > 1) {
					const uint64_t middle = fits + (over - fits) / 2;
					(simulated(middle) > affordable ? over : fits) = middle;
				}
				perRegion = fits;
			}

			for (size_t region = 0; region < regions.size(); region++) {
				const auto begin = grouped.begin() + static_cast<std::ptrdiff_t>(starts[region]);
				const auto end = grouped.begin() + static_cast<std::ptrdiff_t>(starts[region + 1]);
				const size_t count = static_cast<size_t>(end - begin);
				if (count <= perRegion) {
					budget.Active.insert(budget.Active.end(), begin, end);
				} else {
					budget.Windowed = true;
					// The window is the ids ranked `offset` onwards in id order,
					// wrapping. `Active` is sorted below, so only which ids those
					// are matters: two selections find them without sorting the
					// region.
					const size_t offset = static_cast<size_t>((budget.WindowTurn * perRegion) % count);
					const size_t last = offset + static_cast<size_t>(perRegion);
					const auto at = [begin](size_t rank) {
						return begin + static_cast<std::ptrdiff_t>(rank);
					};
					if (last <= count) {
						std::nth_element(begin, at(offset), end);
						std::nth_element(at(offset), at(last), end);
						budget.Active.insert(budget.Active.end(), at(offset), at(last));
					} else {
						const size_t wrapped = last - count;
						std::nth_element(begin, at(wrapped), end);
						std::nth_element(at(wrapped), at(offset), end);
						budget.Active.insert(budget.Active.end(), begin, at(wrapped));
						budget.Active.insert(budget.Active.end(), at(offset), end);
					}
				}
			}
			if (!budget.Windowed) {
				budget.Active.clear();
				return ids.size();
			}
			budget.Active.insert(budget.Active.end(), pinned.begin(), pinned.end());
			std::sort(budget.Active.begin(), budget.Active.end());
			budget.Active.erase(std::unique(budget.Active.begin(), budget.Active.end()), budget.Active.end());
			IndexActive(budget);
			return budget.Active.size();
		}
	}

	namespace {
		// Counts joint rows and records which are solved this tick in
		// `scene::JointAdmission`. Over `limit`, the `limit` lowest entity ids
		// are admitted and the rest sit out as if disabled; nothing latches,
		// so the next tick under the cap admits every row again. Logs once
		// each time the number left out changes.
		void AdmitJoints(ecs::Store &store, uint64_t limit) {
			// Joints in storage are never solved, so they never take a place
			// under the cap from a joint in Workspace. A weld between two anchored
			// parts is not solved either.
			static const LiveWelds NONE;
			PhysicsWorld *world = PreparedWorldMutable(store);
			if (world != nullptr) PipelineInternals::Solver(*world).Welds.Sync(store);
			const LiveWelds &welds = world == nullptr ? NONE : PipelineInternals::Solver(*world).Welds;
			const uint64_t count = welds.Joints().size() + welds.Constraints().size() +
								   store.Query<const scene::Constraint>()
									   .Without<scene::OutsideWorld, scene::PhysicsRootMember>()
									   .Count();
			ChargePhysicsWork(store, PhysicsWorkStage::Admission, count);
			scene::JointAdmission admission{count, 0, std::numeric_limits<uint64_t>::max()};
			if (count > limit) {
				static thread_local std::vector<uint64_t> ids;
				ids.clear();
				ids.reserve(count);
				for (const auto rows : {welds.Joints(), welds.Constraints()})
					for (const ecs::Entity row : rows)
						ids.push_back(row.Id);
				store.Query<const scene::Constraint>()
					.Without<scene::OutsideWorld, scene::PhysicsRootMember>()
					.Each([&](ecs::Entity row, const scene::Constraint &) { ids.push_back(row.Id); });
				// A row may carry two joint components; it is one joint.
				std::sort(ids.begin(), ids.end());
				ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
				ChargePhysicsWork(store, PhysicsWorkStage::Admission, ids.size());
				admission.Joints = ids.size();
				if (ids.size() > limit) {
					admission.Inactive = ids.size() - limit;
					admission.LastAdmitted = limit == 0 ? 0 : ids[limit - 1];
				}
			}
			auto *current = store.ResourceMutable<scene::JointAdmission>();
			const uint64_t before = current == nullptr ? 0 : current->Inactive;
			if (current == nullptr && admission.Inactive == 0) return;
			if (admission.Inactive != before) {
				if (admission.Inactive > 0)
					ENGINE_WARN(
						"joint cap: {} of {} joints inactive past the limit of {}; the lowest entity ids are "
						"solved",
						admission.Inactive,
						admission.Joints,
						limit
					);
				else
					ENGINE_INFO("joint cap: all {} joints active again", admission.Joints);
			}
			store.SetResource(admission);
		}
	}

	void BeginPhysicsWorkTick(ecs::Store &store) {
		auto *budget = EnsureWorkBudget(store);
		if (budget == nullptr) return;
		if (budget->Blocked) FailPhysicsWork(store, budget->ExhaustedStage);
		if (budget->InProgress) {
			if (budget->Tick != store.Time().Tick) FailPhysicsWork(store, PhysicsWorkStage::Admission);
			return;
		}
		if (budget->Tick != store.Time().Tick) {
			budget->Tick = store.Time().Tick;
			budget->Used = 0;
			budget->GridEntriesUsed = 0;
		}
		budget->InProgress = true;
		const auto &limits = budget->Limits;
		ChargePhysicsWork(store, PhysicsWorkStage::Admission, AdmitMovingWindow(store, *budget));
		AdmitPhysicsCount(
			store,
			PhysicsWorkStage::Admission,
			store.Query<const scene::Collider>()
				.Without<scene::OutsideWorld, scene::PhysicsRootMember>()
				.Count(),
			limits.Colliders,
			"colliders"
		);
		AdmitJoints(store, limits.Joints);
		AdmitPhysicsCount(
			store,
			PhysicsWorkStage::Admission,
			store.Query<const scene::EditableMesh>().Count(),
			limits.EditableMeshes,
			"editable meshes"
		);
		// Resident geometry is bounded by `GeometryElements`. Admitting it reads
		// one size per array, so that is the work charged: charging every
		// resident element against the per-tick work budget made a streamed
		// terrain of a few dozen chunks exhaust it on admission alone, every tick.
		uint64_t geometry = 0;
		auto admitGeometry = [&](size_t elements) {
			if (elements > limits.GeometryElements - geometry)
				FailPhysicsWork(store, PhysicsWorkStage::Admission);
			geometry += elements;
			ChargePhysicsWork(store, PhysicsWorkStage::Admission, 1);
		};
		const auto *shapes = scene::CollisionShapesOf(store);
		if (shapes != nullptr) {
			admitGeometry(shapes->Hulls.size());
			admitGeometry(shapes->Meshes.size());
			admitGeometry(shapes->Compounds.size());
			for (const auto &compound : shapes->Compounds) {
				for (const auto &hull : compound.Shape.Hulls) {
					admitGeometry(hull.Points.size());
					admitGeometry(hull.Faces.size());
					admitGeometry(hull.Loops.size());
				}
			}
			for (const auto &hull : shapes->Hulls) {
				admitGeometry(hull.Shape.Points.size());
				admitGeometry(hull.Shape.Faces.size());
				admitGeometry(hull.Shape.Loops.size());
			}
			for (const auto &mesh : shapes->Meshes) {
				admitGeometry(mesh.Shape.Vertices.size());
				admitGeometry(mesh.Shape.Indices.size());
				admitGeometry(mesh.Shape.TriangleBounds.size());
				admitGeometry(mesh.Shape.Hierarchy.size());
				admitGeometry(mesh.Shape.HierarchyTriangles.size());
			}
		}
		if (const auto *ledger = store.Resource<scene::EditableMeshCollision>())
			admitGeometry(ledger->Rows.size());
		// Only meshes a collider names, and only what the collision bake reads:
		// a mesh that is only drawn, and the normals, UVs, colours and alphas
		// of any mesh, are never collided, so they are not physics work.
		std::unordered_set<core::Name> collided;
		// Only colliders in Workspace. A mesh in storage that a Workspace part
		// names is still admitted below through the name it collides under.
		const std::span<const ecs::Entity> editable = scene::ShapedCollidersOf(store).Editable();
		ChargePhysicsWork(store, PhysicsWorkStage::Admission, editable.size());
		for (const ecs::Entity entity : editable)
			if (!store.Has<scene::PhysicsRootMember>(entity))
				collided.insert(store.Get<scene::Collider>(entity)->Geometry);
		store.Each<const scene::EditableMesh>([&](ecs::Entity owner, const scene::EditableMesh &mesh) {
			if (!collided.contains(scene::EditableMeshContentName(store, owner))) return;
			// A split mesh collides through its cells, which are counted as theirs.
			if (scene::EditableMeshSplitsCollision(store, owner, mesh)) return;
			admitGeometry(mesh.Positions.size());
			admitGeometry(mesh.Indices.size());
		});
	}
	// Charges, before the refresh runs, for the editable-mesh collision shapes
	// it is about to build, from the same demand the refresh reads. One demand
	// pass and one mesh walk with binary lookups, so the reservation stays
	// linear in a world that streams hundreds of meshes beside many colliders.
	// Returns the sorted instance ids whose bake waits for a later tick.
	std::vector<uint64_t> ReserveEditableMeshWork(ecs::Store &store) {
		// Splitting a mesh works on a grid of one size, so it costs about the
		// same for every mesh. Under half the default share, so one or two fit
		// a tick.
		constexpr uint64_t COMPOUND_SPLIT_WORK = 3'000'000;
		std::vector<uint64_t> deferred;
		if (!PhysicsWorkActive(store)) return deferred;
		// The same demand the refresh will act on, so nothing is reserved for
		// a shape it will not build.
		std::vector<scene::EditableMeshCollisionDemand> demand;
		scene::CollectEditableMeshCollisionDemand(store, demand);
		ChargePhysicsWork(store, PhysicsWorkStage::EditableMesh, demand.size() + 1);
		if (demand.empty()) return deferred;

		const auto *ledger = store.Resource<scene::EditableMeshCollision>();
		const bool ledgerSorted =
			ledger != nullptr &&
			std::is_sorted(ledger->Rows.begin(), ledger->Rows.end(), [](const auto &left, const auto &right) {
				return left.Instance < right.Instance;
			});
		const auto *shapes = scene::CollisionShapesOf(store);
		store.Each<const scene::EditableMesh>([&](ecs::Entity owner, const scene::EditableMesh &mesh) {
			ChargePhysicsWork(store, PhysicsWorkStage::EditableMesh, 1);
			const auto wanted = std::lower_bound(
				demand.begin(),
				demand.end(),
				owner.Id,
				[](const scene::EditableMeshCollisionDemand &row, uint64_t id) { return row.Instance < id; }
			);
			if (wanted == demand.end() || wanted->Instance != owner.Id || mesh.Positions.empty()) return;
			const bool wantsHull = wanted->Hull;
			const bool wantsCompound = wanted->Compound;

			bool current = false;
			if (ledger != nullptr) {
				if (ledgerSorted) {
					const auto row = std::lower_bound(
						ledger->Rows.begin(),
						ledger->Rows.end(),
						owner.Id,
						[](const scene::EditableMeshCollision::Baked &baked, uint64_t id) {
							return baked.Instance < id;
						}
					);
					current = row != ledger->Rows.end() && row->Instance == owner.Id &&
							  row->Revision == mesh.Revision;
				} else {
					// The refresh canonicalizes the ledger; an unsorted one is a
					// restored or tool-authored ledger seen once.
					for (const auto &row : ledger->Rows) {
						ChargePhysicsWork(store, PhysicsWorkStage::EditableMesh, 1);
						if (row.Instance == owner.Id && row.Revision == mesh.Revision) {
							current = true;
							break;
						}
					}
				}
			}
			if (current && shapes != nullptr) {
				const core::Name name = scene::EditableMeshContentName(store, owner);
				if (shapes->FindMesh(name) && (!wantsHull || shapes->FindHull(name)) &&
					(!wantsCompound || shapes->FindCompound(name)))
					return;
			}
			// A split mesh bakes empty; its cells are charged as meshes of their own.
			if (scene::EditableMeshSplitsCollision(store, owner, mesh) && !wantsHull && !wantsCompound) {
				ChargePhysicsWork(store, PhysicsWorkStage::EditableMesh, 1);
				return;
			}
			const uint64_t points = mesh.Positions.size();
			const auto *budget = PhysicsWorkBudgetOf(store);
			// Bakes may take half a tick's work; the rest is the solver's.
			const uint64_t share = budget->Limits.WorkPerTick / 2;
			// Quickhull repeatedly scans the point set: quadratic. Mesh-only
			// terrain avoids this cost.
			if (wantsHull && points > share / points) FailPhysicsWork(store, PhysicsWorkStage::EditableMesh);
			const uint64_t triangles = mesh.Indices.size() / 3;
			// Balanced median partitions visit each triangle once per tree level.
			const uint64_t cost = (wantsHull ? points * points : 0) +
								  (wantsCompound ? COMPOUND_SPLIT_WORK : 0) + points +
								  triangles * (std::bit_width(triangles) + 8);
			// One mesh that can never fit is a refusal; one that does not fit
			// beside this tick's other bakes waits for a later tick.
			if (cost > share) FailPhysicsWork(store, PhysicsWorkStage::EditableMesh);
			if (budget->Used > share || cost > share - budget->Used) {
				deferred.push_back(owner.Id);
				return;
			}
			ChargePhysicsWork(store, PhysicsWorkStage::EditableMesh, cost);
		});
		std::sort(deferred.begin(), deferred.end());
		return deferred;
	}

	void FinishPhysicsWorkTick(ecs::Store &store) {
		ChargePhysicsWork(store, PhysicsWorkStage::Admission, 0);
		if (auto *budget = PreparedWorkBudgetMutable(store)) {
			// Each crowded region moves on to its next run of bodies.
			if (budget->InProgress && budget->Windowed) budget->WindowTurn++;
			if (budget->InProgress) {
				const uint64_t limit = budget->Limits.WorkPerTick;
				uint64_t &quota = budget->RegionQuota;
				if (quota == 0) quota = INITIAL_REGION_QUOTA;
				if (budget->Used > limit / 4 * 3)
					quota = std::max<uint64_t>(1, quota * 3 / 4);
				else if (budget->Used < limit / 2)
					quota = std::min(budget->Limits.MovingBodies, quota + std::max<uint64_t>(1, quota / 4));
			}
			budget->InProgress = false;
		}
	}
	size_t RemainingPhysicsGridEntries(const PhysicsScope &scope) {
		const PhysicsWorkBudget *budget = scope.Budget;
		if (budget->GridEntriesUsed > budget->Limits.GridEntries)
			FailPhysicsWork(scope, PhysicsWorkStage::BroadphaseSync);
		return static_cast<size_t>(budget->Limits.GridEntries - budget->GridEntriesUsed);
	}

	spatial::TraversalBudget PhysicsTraversalBudget(const PhysicsScope &scope) {
		ChargePhysicsWork(scope, PhysicsWorkStage::Broadphase, 0);
		const PhysicsWorkBudget *budget = scope.Budget;
		return spatial::TraversalBudget{
			PhysicsWorkActive(scope) ? static_cast<size_t>(budget->Limits.WorkPerTick - budget->Used)
									 : std::numeric_limits<size_t>::max()
		};
	}
	void FinishPhysicsTraversal(
		const PhysicsScope &scope,
		PhysicsWorkStage stage,
		const spatial::TraversalBudget &budget,
		size_t initial
	) {
		ChargePhysicsWork(scope, stage, initial - budget.Remaining);
		if (budget.Exhausted) FailPhysicsWork(scope, stage);
		if (PhysicsWorkBudget *status = scope.Budget; status && status->InProgress)
			status->GridEntriesUsed += budget.GeneratedEntries;
	}
	void ChargePhysicsPairWork(
		const PhysicsScope &scope,
		PhysicsWorkStage stage,
		const ShapeInstance &first,
		const ShapeInstance &second
	) {
		// All the hulls of both would be many times what a pair costs: a heap of
		// bowls would spend a tick's share on hulls that are nowhere near.
		if (NamesCompound(first, second)) {
			ChargePhysicsWork(scope, stage, CompoundPairWork(first, second, 0.0f));
			return;
		}
		const ShapeInstance *mesh = first.Mesh ? &first : second.Mesh ? &second : nullptr;
		if (mesh == nullptr) {
			ChargePhysicsWork(scope, stage, PhysicsShapeWork(first));
			ChargePhysicsWork(scope, stage, PhysicsShapeWork(second));
			return;
		}
		const ShapeInstance &convex = mesh == &first ? second : first;
		ChargePhysicsWork(scope, stage, mesh->Mesh->Hierarchy.size());
		ChargePhysicsWork(
			scope, stage, std::max(mesh->Mesh->TriangleCount(), mesh->Mesh->HierarchyTriangles.size())
		);
		// Each retained triangle opens its own weighted convex kernel. Separate
		// checked charges avoid overflowing a geometry-size product.
		const size_t kernels = std::min<size_t>(mesh->Mesh->TriangleCount(), 64);
		for (size_t kernel = 0; kernel < kernels; ++kernel) {
			ChargePhysicsWork(scope, stage, PhysicsShapeWork(convex));
			ChargePhysicsWork(scope, stage, 4); // One kernel and its triangle's three points.
		}
	}

	uint64_t PhysicsPairWork(const ShapeInstance &first, const ShapeInstance &second, float reach) {
		if (NamesCompound(first, second)) return CompoundPairWork(first, second, reach);
		constexpr uint64_t MAXIMUM = std::numeric_limits<uint64_t>::max();
		const auto add = [](uint64_t total, uint64_t units) {
			return units > MAXIMUM - total ? MAXIMUM : total + units;
		};
		const ShapeInstance *mesh = first.Mesh ? &first : second.Mesh ? &second : nullptr;
		if (mesh == nullptr) return add(PhysicsShapeWork(first), PhysicsShapeWork(second));
		const ShapeInstance &convex = mesh == &first ? second : first;
		uint64_t total =
			add(mesh->Mesh->Hierarchy.size(),
				std::max(mesh->Mesh->TriangleCount(), mesh->Mesh->HierarchyTriangles.size()));
		const size_t kernels = std::min<size_t>(mesh->Mesh->TriangleCount(), 64);
		for (size_t kernel = 0; kernel < kernels; ++kernel)
			total = add(add(total, PhysicsShapeWork(convex)), 4);
		return total;
	}

	uint64_t PhysicsShapeWork(const ShapeInstance &shape) {
		// One unit is a node/triangle visit or a bounded analytic/convex kernel,
		// not an individual floating-point operation inside that kernel.
		uint64_t work = 1;
		if (shape.Mesh)
			work += shape.Mesh->Hierarchy.size() +
					std::max(shape.Mesh->TriangleCount(), shape.Mesh->HierarchyTriangles.size()) +
					std::min<size_t>(shape.Mesh->TriangleCount(), 64);
		if (shape.Compound) {
			work += shape.Compound->Nodes.size();
			for (const collision::ConvexHull &hull : shape.Compound->Hulls)
				work += hull.Points.size() + hull.Faces.size() + hull.Loops.size();
		}
		if (shape.Hull)
			work += shape.Hull->Points.size() + shape.Hull->Faces.size() + shape.Hull->Loops.size();
		return work;
	}
}
