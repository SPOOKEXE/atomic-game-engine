#include <engine/core/Bytes.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/content/FittedShapes.hpp>
#include <engine/scene/editable/EditableMesh.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>

namespace engine::scene {

	namespace fitted {
		// A fit that moves no point of a shape further than this is none, so a mesh
		// at its natural size keeps the one shared shape. Larger than the rounding
		// of a size read back from a box, and far under what a contact resolves.
		constexpr float LEAST_MOVE = 5e-4f;
		constexpr float LEAST_MOVE_SHARE = 2e-6f;

		bool Finite(const core::Vector3 &value) {
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}

		// Whether `fit` leaves a shape with these bounds where it is.
		bool Stays(const MeshFit &fit, const core::AABB &bounds) {
			const auto still = [](float at, float centre, float stretch) {
				return std::abs((at - centre) * stretch - at) <= LEAST_MOVE + LEAST_MOVE_SHARE * std::abs(at);
			};
			const auto both = [&](const core::Vector3 &at) {
				return still(at.X, fit.Centre.X, fit.Stretch.X) && still(at.Y, fit.Centre.Y, fit.Stretch.Y) &&
					   still(at.Z, fit.Centre.Z, fit.Stretch.Z);
			};
			return both(bounds.Minimum) && both(bounds.Maximum);
		}

		size_t KindAt(ShapeKind kind) {
			return kind == ShapeKind::Hull ? 0 : (kind == ShapeKind::Mesh ? 1 : 2);
		}

		void SortUnique(std::vector<ecs::Entity> &entities) {
			std::ranges::sort(entities, {}, &ecs::Entity::Id);
			const auto rest = std::ranges::unique(entities);
			entities.erase(rest.begin(), rest.end());
		}
	}

	// What one `Sync` works from: the authored shapes met so far, and the rows
	// that need another copy.
	struct FittedShapes::Pass {
		// arch-waiver ecs-copy: a view of the store's baked shapes for one sync.
		const CollisionShapes *Shapes = nullptr;
		std::unordered_map<core::Name, Source> Sources;
		struct Want {
			uint32_t Place = 0;
			Key Wanted;
			ColliderGeometry From;
			uint64_t Work = 0;
		};
		std::vector<Want> Wants;

		const Source &Of(core::Name name) {
			const auto [found, added] = Sources.try_emplace(name);
			if (!added || Shapes == nullptr) return found->second;
			Source &source = found->second;
			if (const auto *row = Shapes->HullRowOf(name)) {
				source.Shapes.Hull = row->Shape.get();
				source.Editions[0] = row->Edition;
			}
			if (const auto *row = Shapes->MeshRowOf(name)) {
				source.Shapes.Mesh = row->Shape.get();
				source.Editions[1] = row->Edition;
			}
			if (const auto *row = Shapes->CompoundRowOf(name)) {
				source.Shapes.Compound = row->Shape.get();
				source.Editions[2] = row->Edition;
			}
			return source;
		}
	};

	ColliderGeometry FitGeometry(const ColliderGeometry &from, const MeshFit &fit, FittedCopy &into) {
		ColliderGeometry placed;
		if (from.Hull != nullptr) {
			into.Hull = collision::RefitHull(*from.Hull, fit.Centre, fit.Stretch);
			placed.Hull = &into.Hull;
		}
		if (from.Mesh != nullptr) {
			into.Mesh = collision::RefitMesh(*from.Mesh, fit.Centre, fit.Stretch);
			placed.Mesh = &into.Mesh;
		}
		if (from.Compound != nullptr) {
			into.Compound = collision::RefitCompound(*from.Compound, fit.Centre, fit.Stretch);
			placed.Compound = &into.Compound;
		}
		return placed;
	}

	size_t FittedShapes::KeyHash::operator()(const Key &key) const {
		uint64_t hash = 0xCBF2'9CE4'8422'2325ull ^ key.Edition;
		const auto mix = [&hash](uint32_t bits) { hash = (hash ^ bits) * 0x0000'0100'0000'01B3ull; };
		mix(key.Geometry.Id());
		mix(static_cast<uint32_t>(key.Kind));
		// Zero is added so that the two zeros, which are equal, hash alike.
		for (const float value :
			 {key.Fit.Centre.X,
			  key.Fit.Centre.Y,
			  key.Fit.Centre.Z,
			  key.Fit.Stretch.X,
			  key.Fit.Stretch.Y,
			  key.Fit.Stretch.Z})
			mix(std::bit_cast<uint32_t>(value + 0.0f));
		return static_cast<size_t>(hash);
	}

	bool FittedShapes::Find(ecs::Entity owner, const Collider &collider, ColliderGeometry &out) const {
		const uint32_t place = Places.Find(owner.Id);
		if (place == core::IdMap::NOTHING) return false;
		const Row &row = Rows[place];
		// A collider written since the last sync names another shape.
		if (row.Geometry != collider.Geometry || row.Kind != collider.Shape) return false;
		if (row.Shape == nullptr) return row.Waiting;
		if (row.Kind == ShapeKind::Hull) out.Hull = &row.Shape->Hull;
		if (row.Kind == ShapeKind::Mesh) out.Mesh = &row.Shape->Mesh;
		if (row.Kind == ShapeKind::Compound) out.Compound = &row.Shape->Compound;
		out.Edition = row.Shape->Edition;
		return true;
	}

	size_t FittedShapes::CopyCount() const {
		return static_cast<size_t>(std::ranges::count_if(Copies, [](const auto &entry) {
			return !entry.second.expired();
		}));
	}

	bool FittedShapes::BoxOf(const ecs::Store &store, core::Name mesh, core::AABB &box) {
		uint64_t instance = 0;
		if (!EditableMeshInstanceOf(mesh, instance)) {
			const CollisionShapes *shapes = CollisionShapesOf(store);
			const collision::TriangleMesh *shape = shapes != nullptr ? shapes->FindMesh(mesh) : nullptr;
			if (shape == nullptr || shape->TriangleCount() == 0) return false;
			box = shape->Bounds;
			return true;
		}
		// Measured from its own arrays, because its baked shape is empty when it is
		// large and may be a revision behind.
		const ecs::Entity entity{instance};
		const EditableMesh *source = store.Alive(entity) ? store.Get<EditableMesh>(entity) : nullptr;
		if (source == nullptr || source->Positions.empty()) return false;
		const EditableMeshFit *fit = store.Get<EditableMeshFit>(entity);
		const auto [found, added] = Boxes.try_emplace(instance);
		if (fit != nullptr) {
			// Not remembered: the revision does not say when the fit is taken away.
			box = DrawnBoxOf(*source, fit);
			found->second = MeshBox{source->Revision - 1, box};
			return true;
		}
		if (added || found->second.Revision != source->Revision)
			found->second = MeshBox{source->Revision, DrawnBoxOf(*source, nullptr)};
		box = found->second.Box;
		return true;
	}

	// Lists the owners whose collider, part or drawn mesh was written, joined or
	// left since the last sync, and every collider when that is not known.
	void FittedShapes::Gather(
		ecs::Store &store, const CollisionShapes *shapes, std::vector<ecs::Entity> &changed
	) {
		static const core::Name reader("scene.fitted-shapes");
		const std::array subjects{
			ecs::Components::Of<Collider>(),
			ecs::Components::Of<Visual>(),
			ecs::Components::Of<Bounds>(),
			ecs::Components::Of<EditableMesh>(),
			ecs::Components::Of<EditableMeshFit>(),
			ecs::Components::Of<OutsideWorld>(),
		};
		const std::span written = std::span(subjects).first(Versions.size());
		const bool observed = std::ranges::all_of(written, [&](ecs::ComponentId id) {
			return store.ComponentChangeVersion(id) != 0;
		});
		if (observed && ecs::TakeMembership(store, reader, subjects, changed, written)) {
			const auto list = [&]<class T>(size_t at) {
				const uint64_t version = store.ComponentChangeVersion<T>();
				if (version == Versions[at]) return;
				const std::span<const ecs::Entity> rows = store.ChangedEntitiesOf<T>();
				changed.insert(changed.end(), rows.begin(), rows.end());
			};
			list.template operator()<Collider>(0);
			list.template operator()<Visual>(1);
			list.template operator()<Bounds>(2);
			list.template operator()<EditableMesh>(3);
			list.template operator()<EditableMeshFit>(4);
			changed.insert(changed.end(), Unfinished.begin(), Unfinished.end());
			ListUsers(store, shapes, changed);
		} else {
			changed.clear();
			Boxes.clear();
			for (const Row &row : Rows)
				if (row.Owner != ecs::NULL_ENTITY) changed.push_back(row.Owner);
			store.Query<const Collider>().Without<OutsideWorld>().Each([&](ecs::Entity entity,
																		   const Collider &collider) {
				if (NamesBakedShape(collider.Shape)) changed.push_back(entity);
			});
		}
		for (size_t at = 0; at < Versions.size(); at++)
			Versions[at] = store.ComponentChangeVersion(subjects[at]);
		ShapesEdition = shapes != nullptr ? shapes->Edition() : 0;
		Unfinished.clear();
		fitted::SortUnique(changed);
	}

	// Adds the owners that use a mesh or a shape that was made again.
	void FittedShapes::ListUsers(
		const ecs::Store &store, const CollisionShapes *shapes, std::vector<ecs::Entity> &changed
	) {
		std::vector<core::Name> names;
		const bool known =
			shapes == nullptr ? ShapesEdition == 0 : shapes->ChangedSince(ShapesEdition, names);
		std::vector<uint64_t> meshes;
		for (const ecs::Entity entity : changed)
			if (Boxes.contains(entity.Id) || store.Has<EditableMesh>(entity)) meshes.push_back(entity.Id);
		if (known && names.empty() && meshes.empty()) return;
		const auto idOf = [](core::Name name) { return name.Id(); };
		std::ranges::sort(names, {}, idOf);
		std::ranges::sort(meshes);
		const auto uses = [&](core::Name name) {
			return std::ranges::binary_search(names, name.Id(), {}, idOf);
		};
		for (const Row &row : Rows) {
			if (row.Owner == ecs::NULL_ENTITY) continue;
			if (!known || uses(row.Geometry) || uses(row.Drawn) ||
				(row.DrawnInstance != 0 && std::ranges::binary_search(meshes, row.DrawnInstance)))
				changed.push_back(row.Owner);
		}
	}

	void FittedShapes::Give(Row &row, const Key &key, std::shared_ptr<const FittedCopy> shape) {
		const bool waited = std::exchange(row.Waiting, false);
		row.Made = key;
		if (row.Shape == shape && !waited) return;
		if (row.Shape != nullptr) Retired.push_back(std::move(row.Shape));
		row.Shape = std::move(shape);
		MovedOwners.push_back(row.Owner);
	}

	void FittedShapes::Drop(ecs::Entity entity) {
		const uint32_t place = Places.Find(entity.Id);
		if (place == core::IdMap::NOTHING) return;
		Give(Rows[place], Key{}, nullptr);
		Rows[place] = Row{};
		Places.Erase(entity.Id);
		Vacant.push_back(place);
	}

	// Puts one collider's row right, and lists it when it needs another copy.
	void FittedShapes::Look(const ecs::Store &store, ecs::Entity entity, Pass &pass) {
		const Collider *collider = store.Alive(entity) ? store.Get<Collider>(entity) : nullptr;
		if (collider == nullptr || !NamesBakedShape(collider->Shape) || !collider->Geometry.IsValid() ||
			store.Has<OutsideWorld>(entity)) {
			Drop(entity);
			return;
		}
		const Visual *visual = store.Get<Visual>(entity);
		const Bounds *bounds = store.Get<Bounds>(entity);
		if (visual == nullptr || !visual->Mesh.IsValid() || bounds == nullptr) {
			Drop(entity);
			return;
		}

		uint32_t place = Places.Find(entity.Id);
		if (place == core::IdMap::NOTHING) {
			place = static_cast<uint32_t>(Rows.size());
			if (Vacant.empty()) {
				Rows.emplace_back();
			} else {
				place = Vacant.back();
				Vacant.pop_back();
			}
			Rows[place].Owner = entity;
			Places.Set(entity.Id, place);
		}
		Row &row = Rows[place];
		if (row.Geometry != collider->Geometry || row.Kind != collider->Shape) {
			Give(row, Key{}, nullptr);
			row.Geometry = collider->Geometry;
			row.Kind = collider->Shape;
		}
		if (row.Drawn != visual->Mesh) {
			row.Drawn = visual->Mesh;
			row.DrawnInstance = 0;
			(void)EditableMeshInstanceOf(row.Drawn, row.DrawnInstance);
		}

		const Source &source = pass.Of(row.Geometry);
		Key wanted;
		uint64_t work = 0;
		core::AABB shape;
		if (row.Kind == ShapeKind::Hull && source.Shapes.Hull != nullptr) {
			work = source.Shapes.Hull->Points.size() + source.Shapes.Hull->Loops.size();
			shape = source.Shapes.Hull->Bounds;
		} else if (row.Kind == ShapeKind::Mesh && source.Shapes.Mesh != nullptr) {
			// A mesh split into cells is baked empty, and the cells are cut fitted.
			work = source.Shapes.Mesh->TriangleCount();
			work += work != 0 ? source.Shapes.Mesh->Vertices.size() : 0;
			shape = source.Shapes.Mesh->Bounds;
		} else if (row.Kind == ShapeKind::Compound && source.Shapes.Compound != nullptr) {
			for (const collision::ConvexHull &hull : source.Shapes.Compound->Hulls)
				work += hull.Points.size() + hull.Loops.size();
			shape = source.Shapes.Compound->Bounds;
		}
		core::AABB box;
		bool drawn = false;
		if (work != 0) {
			if (row.DrawnInstance != 0) {
				drawn = BoxOf(store, row.Drawn, box);
			} else if (const Source &picture = pass.Of(row.Drawn);
					   picture.Shapes.Mesh != nullptr && picture.Shapes.Mesh->TriangleCount() != 0) {
				box = picture.Shapes.Mesh->Bounds;
				drawn = true;
			}
		}
		if (drawn) {
			const MeshFit fit = FitMesh(box, bounds->HalfExtent * 2.0f);
			if (fitted::Finite(fit.Centre) && fitted::Finite(fit.Stretch) && !fitted::Stays(fit, shape))
				wanted = Key{
					row.Geometry, row.Kind, pass.Of(row.Geometry).Editions[fitted::KindAt(row.Kind)], fit
				};
		}
		if (wanted == Key{}) {
			Give(row, wanted, nullptr);
			return;
		}
		if (row.Shape != nullptr && row.Made == wanted) return;
		if (const auto held = Copies.find(wanted); held != Copies.end())
			if (std::shared_ptr<const FittedCopy> copy = held->second.lock()) {
				Give(row, wanted, std::move(copy));
				return;
			}
		ColliderGeometry from;
		const ColliderGeometry &named = pass.Of(row.Geometry).Shapes;
		if (row.Kind == ShapeKind::Hull) from.Hull = named.Hull;
		if (row.Kind == ShapeKind::Mesh) from.Mesh = named.Mesh;
		if (row.Kind == ShapeKind::Compound) from.Compound = named.Compound;
		pass.Wants.push_back({place, wanted, from, work});
	}

	void FittedShapes::Make(Pass &pass, uint64_t limit) {
		if (pass.Wants.empty()) return;
		ENGINE_PROFILE_CAT("fitted collision", core::ProfileCategory::Physics);
		ENGINE_DELTA("scene.collision.fitted.make");
		// By owner, starting past the last one served.
		std::ranges::sort(pass.Wants, {}, [this](const Pass::Want &want) {
			return Rows[want.Place].Owner.Id - Turn - 1;
		});
		struct Build {
			// arch-waiver ecs-copy: a view of one wish for the length of the build.
			const Pass::Want *From = nullptr;
			std::shared_ptr<FittedCopy> Made;
		};
		std::vector<Build> builds;
		std::unordered_map<Key, size_t, KeyHash> places;
		for (const Pass::Want &want : pass.Wants) {
			if (places.contains(want.Wanted)) continue;
			if (!builds.empty() && (PlacedWork >= limit || want.Work > limit - PlacedWork)) continue;
			PlacedWork += want.Work;
			places.emplace(want.Wanted, builds.size());
			builds.push_back({&want, std::make_shared<FittedCopy>()});
			builds.back().Made->Edition = CollisionShapes::NextEdition();
		}
		// The store is only read until every worker has joined, so the shapes
		// copied from stay where they are.
		parallel::Jobs::For(
			builds.size(),
			1,
			[&builds](size_t begin, size_t end) {
				for (size_t at = begin; at < end; at++) {
					const Pass::Want &want = *builds[at].From;
					(void)FitGeometry(want.From, want.Wanted.Fit, *builds[at].Made);
				}
			},
			2
		);
		for (const Pass::Want &want : pass.Wants) {
			Row &row = Rows[want.Place];
			const auto built = places.find(want.Wanted);
			if (built == places.end()) {
				if (row.Shape == nullptr && !row.Waiting) {
					row.Waiting = true;
					MovedOwners.push_back(row.Owner);
				}
				Unfinished.push_back(row.Owner);
				continue;
			}
			if (Unfinished.empty()) Turn = row.Owner.Id;
			Copies.insert_or_assign(want.Wanted, builds[built->second].Made);
			Give(row, want.Wanted, builds[built->second].Made);
		}
	}

	void FittedShapes::Sync(ecs::Store &store, uint64_t limit) {
		MovedOwners.clear();
		Retired.clear();
		PlacedWork = 0;
		const CollisionShapes *shapes = CollisionShapesOf(store);
		if (shapes == nullptr && Rows.size() == Vacant.size()) return;

		static thread_local std::vector<ecs::Entity> changed;
		Gather(store, shapes, changed);
		// Read again: the journal may be a new resource, which may move this one.
		shapes = CollisionShapesOf(store);
		if (changed.empty()) return;

		ENGINE_DELTA("scene.collision.fitted.look");
		Pass pass;
		pass.Shapes = shapes;
		for (const ecs::Entity entity : changed)
			Look(store, entity, pass);
		Make(pass, limit);
		fitted::SortUnique(MovedOwners);

		// Forgets what nothing holds any more, now and then.
		if (Copies.size() > Rows.size() + 64)
			std::erase_if(Copies, [](const auto &entry) { return entry.second.expired(); });
		if (Boxes.size() > Rows.size() + 64)
			std::erase_if(Boxes, [&](const auto &entry) {
				return !store.Alive(ecs::Entity{entry.first}) ||
					   !store.Has<EditableMesh>(ecs::Entity{entry.first});
			});
	}

	const FittedShapes &RefreshFittedShapes(ecs::Store &store, uint64_t limit) {
		if (!store.HasResource<FittedShapes>()) store.SetResource(FittedShapes{});
		// Taken out while it reads the world: the journal may be a new resource,
		// and adding one may move this.
		FittedShapes copies = std::move(*store.ResourceMutable<FittedShapes>());
		copies.Sync(store, limit);
		FittedShapes &held = *store.ResourceMutable<FittedShapes>();
		held = std::move(copies);
		return held;
	}

	MeshFit DrawnFitOf(ecs::Store &store, ecs::Entity part) {
		const Visual *visual = store.Get<Visual>(part);
		const Bounds *bounds = store.Get<Bounds>(part);
		if (visual == nullptr || !visual->Mesh.IsValid() || bounds == nullptr) return {};
		return DrawnFitOf(store, visual->Mesh, bounds->HalfExtent * 2.0f);
	}

	MeshFit DrawnFitOf(ecs::Store &store, core::Name mesh, const core::Vector3 &size) {
		if (!mesh.IsValid()) return {};
		if (!store.HasResource<FittedShapes>()) store.SetResource(FittedShapes{});
		core::AABB box;
		if (!store.ResourceMutable<FittedShapes>()->BoxOf(store, mesh, box)) return {};
		const MeshFit fit = FitMesh(box, size);
		return fitted::Finite(fit.Centre) && fitted::Finite(fit.Stretch) && !fitted::Stays(fit, box)
				   ? fit
				   : MeshFit{};
	}

	ColliderShapes::ColliderShapes(const ecs::Store &store)
		: Named(CollisionShapesOf(store)), Fitted(store.Resource<FittedShapes>()) {}

	ColliderGeometry ColliderShapes::Look(ecs::Entity owner, const Collider &collider) const {
		ColliderGeometry found;
		if (Fitted != nullptr && Fitted->Find(owner, collider, found)) return found;
		const auto take = [&found](const auto *row, auto &shape) {
			if (row == nullptr) return;
			shape = row->Shape.get();
			found.Edition = row->Edition;
		};
		if (collider.Shape == ShapeKind::Hull) take(Named->HullRowOf(collider.Geometry), found.Hull);
		if (collider.Shape == ShapeKind::Mesh) take(Named->MeshRowOf(collider.Geometry), found.Mesh);
		if (collider.Shape == ShapeKind::Compound)
			take(Named->CompoundRowOf(collider.Geometry), found.Compound);
		return found;
	}

	void RegisterFittedShapes() {
		ecs::Components::Register<FittedShapes>(
			"scene.FittedShapes",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				for (size_t at = 0; at < count; at++)
					static_cast<FittedShapes *>(destination)[at] = FittedShapes{};
			}
		);
	}
}
