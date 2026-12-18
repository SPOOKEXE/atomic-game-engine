// See `engine/deform/ClothSystem.hpp`.

#include "ClothHandoff.hpp"
#include "DeformColliders.hpp"
#include "DeviceGroup.hpp"
#include "Inertia.hpp"
#include "OriginShift.hpp"
#include "PartColliders.hpp"
#include "ParticleView.hpp"
#include "StepCapture.hpp"
#include "WorldLease.hpp"

#include <engine/core/FrameGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/deform/ClothSystem.hpp>
#include <engine/deform/Presentation.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/deform/BoneControllers.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/deform/DeformCollider.hpp>
#include <engine/scene/deform/DeviceCloth.hpp>
#include <engine/scene/deform/MeshTracker.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/scene/streaming/WorldOrigin.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <optional>

namespace engine::deform {

	namespace {
		// How far from the cloth a part's frame is remembered: as far as a
		// collider may move in a step and still be swept (Settings::SweepLimit).
		constexpr float SWEEP_REACH = 20.0f;

		// How far past the cloth and its thickness parts are gathered.
		constexpr float PART_REACH = 2.0f;

		// How far in a step one cloth may shove a part toward another that is
		// solved beside it. One shoved further is met a step late.
		constexpr float SHOVE_REACH = 4.0f;

		struct LatticeSlot {
			ecs::Entity Entity;
			deform::Lattice Grid;
			// Grid triangles whose three links are whole, rebuilt after a tear.
			std::vector<uint32_t> Drawn;
			// Per triangle, the links along its three edges.
			std::vector<std::array<uint32_t, 3>> TriangleLinks;
			// SIZE_MAX makes the next draw recount the drawn triangles.
			size_t TornSeen = 0;
			bool MeshBuilt = false;
			// Whether the last draw added the particle spheres.
			bool DrewParticles = false;
			// The UV layout the mesh was last drawn with.
			LatticeUVLayout DrawnUVs = LatticeUVLayout::Rest;
			// What `Tune` last gave its links; Tuned is false until the first.
			LatticeMaterial Material;
			scene::ClothStretchMode Mode = scene::ClothStretchMode::Fixed;
			bool Tuned = false;
		};

		struct AnchorSlot {
			ecs::Entity Target;
			// Its lattice's index in `GroupState::Lattices`.
			size_t Lattice = 0;
			float Strength = 1.0f;
			std::vector<uint32_t> Particles;
			// Each particle's place in the target's frame (or in the world when
			// the target is nil), captured at build.
			std::vector<Vector3> Offsets;
			// Where each particle's target was at the last step, so this step
			// can move it there along the way; empty before the first.
			std::vector<Vector3> LastTargets;
		};

		struct GroupState {
			uint64_t Signature = 0;
			ParticleSystem System;
			std::vector<LatticeSlot> Lattices;
			std::vector<AnchorSlot> Anchors;
			// Lattices are sewn, so tethers run along the links.
			bool Sewn = false;
			size_t Torn = 0;
			// Inverse masses of particles a script pinned, to give back.
			std::map<uint32_t, float> Pinned;
			// The last step's substep length, which turns a velocity into the
			// position-minus-previous the solver integrates.
			float Substep = 1.0f / 240.0f;
			// Each collider part's frame at the last step, by entity, so this
			// step sweeps the cloth against how far it moved since.
			std::map<uint64_t, CFrame> LastFrames;
			// The same for the DeformColliders of its ColliderGroup.
			std::map<uint64_t, CFrame> LastColliderFrames;
			// The inertia block's reference frame at the last step.
			std::optional<CFrame> Reference;
			// While the device solves the group, `System` holds where its
			// particles were some frames ago.
			detail::DeviceGroup Device;
			// Something on this side reads or moves its particles, so the
			// device does not get it again until it is rebuilt.
			bool Asked = false;
			// Times `Tune` gave its links new rests, compliances or tethers.
			uint64_t Tuned = 0;
		};

		// The device's solve costs the host about half a millisecond however
		// little cloth there is, which is what this many particles cost here
		// (`just device-cloth-bench`). Cloth already there stays until the
		// world has half as much.
		constexpr size_t DEVICE_PARTICLES = 1024;

		struct WorldState {
			std::map<uint64_t, GroupState> Groups;
			// Particles the device could have solved at the last step.
			size_t Solvable = 0;
			bool UsesDevice = false;
		};

		// Worlds by `Store::Identity`. A step only touches its own world's
		// entry, and the lock covers the map, not the solve.
		std::mutex &WorldsLock() {
			static std::mutex lock;
			return lock;
		}

		// Never destroyed, since a world in a static outlives statics made after
		// it and forgets itself here as it goes.
		std::map<uint64_t, WorldState> &Worlds() {
			static auto &worlds = *new std::map<uint64_t, WorldState>;
			return worlds;
		}

		WorldState *WorldOf(const ecs::Store &store, bool create) {
			std::lock_guard guard(WorldsLock());
			auto &worlds = Worlds();
			const auto found = worlds.find(store.Identity());
			if (found != worlds.end()) return &found->second;
			if (!create) return nullptr;
			return &worlds[store.Identity()];
		}

		void ForgetClothWorld(uint64_t identity) {
			scene::ForgetDeviceCloth(identity);
			(void)detail::TakeCloth(identity);
			std::lock_guard guard(WorldsLock());
			Worlds().erase(identity);
		}

		// The device's board is not moved: the renderer offers again under the
		// new identity on its next frame, and a group it held meanwhile goes
		// back to the CPU as when an offer lapses.
		void MoveClothWorld(uint64_t from, uint64_t to) {
			scene::ForgetDeviceCloth(from);
			if (std::optional<detail::ClothHandoff> left = detail::TakeCloth(from))
				detail::LeaveCloth(to, std::move(*left));
			std::lock_guard guard(WorldsLock());
			detail::Rekey(Worlds(), from, to);
		}

		uint64_t Mix(uint64_t hash, const void *data, size_t size) {
			const auto *bytes = static_cast<const unsigned char *>(data);
			for (size_t i = 0; i < size; ++i)
				hash = (hash ^ bytes[i]) * 1099511628211ull;
			return hash;
		}

		LatticeEdge EdgeOf(scene::ClothEdge edge) {
			return LatticeEdge(uint8_t(edge));
		}

		// The frame an anchor follows, or nullopt when the target is gone.
		std::optional<CFrame> TargetFrame(const ecs::Store &store, ecs::Entity target) {
			return scene::TargetFrameOf(store, target);
		}

		// What a group's cloth is built from. With `moved`, what it will be
		// once every lattice has moved that far.
		uint64_t SignatureOf(
			const ecs::Store &store,
			ecs::Entity group,
			const std::vector<ecs::Entity> &lattices,
			const std::vector<ecs::Entity> &seams,
			const std::vector<ecs::Entity> &anchors,
			const Vector3 &moved = Vector3()
		) {
			uint64_t hash = 1469598103934665603ull;
			hash = Mix(hash, &group.Id, sizeof(group.Id));
			for (const ecs::Entity e : lattices) {
				hash = Mix(hash, &e.Id, sizeof(e.Id));
				// TearStretch is read each step, so changing it keeps the cloth.
				scene::ClothLattice row = *store.Get<scene::ClothLattice>(e);
				row.TearStretch = 0.0f;
				row.Origin.Position = row.Origin.Position + moved;
				hash = Mix(hash, &row, sizeof(row));
			}
			for (const ecs::Entity e : seams) {
				hash = Mix(hash, &e.Id, sizeof(e.Id));
				hash = Mix(hash, store.Get<scene::ClothSeam>(e), sizeof(scene::ClothSeam));
			}
			for (const ecs::Entity e : anchors) {
				hash = Mix(hash, &e.Id, sizeof(e.Id));
				hash = Mix(hash, store.Get<scene::ClothAnchor>(e), sizeof(scene::ClothAnchor));
				const ecs::Entity parent = store.ParentOf(e);
				hash = Mix(hash, &parent.Id, sizeof(parent.Id));
			}
			return hash;
		}

		void Build(
			const ecs::Store &store,
			GroupState &state,
			const std::vector<ecs::Entity> &lattices,
			const std::vector<ecs::Entity> &seams,
			const std::vector<ecs::Entity> &anchors
		) {
			state.System = ParticleSystem();
			state.Lattices.clear();
			state.Anchors.clear();
			state.Torn = 0;
			state.Pinned.clear();
			state.Device = {};
			state.Asked = false;
			for (const ecs::Entity e : lattices) {
				const scene::ClothLattice &authored = *store.Get<scene::ClothLattice>(e);
				LatticeShape shape;
				shape.Columns = uint32_t(std::clamp(authored.Columns, 2, 256));
				shape.Rows = uint32_t(std::clamp(authored.Rows, 2, 256));
				shape.Width = authored.Width;
				shape.Height = authored.Height;
				shape.Frame = authored.Origin;
				shape.Mass = authored.Mass;
				shape.Elasticity = authored.Elasticity;
				shape.Rigidity = authored.Rigidity;
				const size_t firstLink = state.System.Links.size();
				LatticeSlot slot;
				slot.Entity = e;
				slot.Grid = BuildLattice(state.System, shape);
				// Which link joins each pair, so a torn edge can drop its triangles.
				std::map<std::pair<uint32_t, uint32_t>, uint32_t> byPair;
				for (size_t l = firstLink; l < state.System.Links.size(); ++l) {
					const Link &link = state.System.Links[l];
					byPair[{std::min(link.A, link.B), std::max(link.A, link.B)}] = uint32_t(l);
				}
				const auto &t = slot.Grid.Triangles;
				for (size_t i = 0; i < t.size(); i += 3) {
					std::array<uint32_t, 3> links{};
					for (int k = 0; k < 3; ++k) {
						const uint32_t a = t[i + size_t(k)], b = t[i + size_t((k + 1) % 3)];
						const auto found = byPair.find({std::min(a, b), std::max(a, b)});
						links[size_t(k)] = found == byPair.end() ? UINT32_MAX : found->second;
					}
					slot.TriangleLinks.push_back(links);
				}
				// BuildLattice added its faces, for shapes smaller than a cell.
				slot.Drawn = slot.Grid.Triangles;
				state.Lattices.push_back(std::move(slot));
			}
			auto slotOf = [&](ecs::Entity e) -> const LatticeSlot * {
				for (const LatticeSlot &slot : state.Lattices)
					if (slot.Entity == e) return &slot;
				return nullptr;
			};
			for (const ecs::Entity e : seams) {
				const scene::ClothSeam &seam = *store.Get<scene::ClothSeam>(e);
				const LatticeSlot *a = slotOf(seam.LatticeA), *b = slotOf(seam.LatticeB);
				if (a == nullptr || b == nullptr) continue;
				Seam(
					state.System,
					a->Grid.Edge(EdgeOf(seam.EdgeA)),
					b->Grid.Edge(EdgeOf(seam.EdgeB)),
					seam.Reversed,
					StretchCompliance(seam.Elasticity),
					seam.CloseGap
				);
			}
			for (const ecs::Entity e : anchors) {
				const scene::ClothAnchor &authored = *store.Get<scene::ClothAnchor>(e);
				const LatticeSlot *slot = slotOf(store.ParentOf(e));
				if (slot == nullptr || !authored.Enabled) continue;
				AnchorSlot anchor;
				anchor.Target = authored.Target;
				anchor.Lattice = size_t(slot - state.Lattices.data());
				anchor.Strength = authored.Strength;
				const deform::Lattice &grid = slot->Grid;
				switch (authored.Region) {
				case scene::ClothAnchorRegion::Point:
					anchor.Particles.push_back(grid.Particle(
						uint32_t(std::clamp(authored.Column, 0, int32_t(grid.Columns) - 1)),
						uint32_t(std::clamp(authored.Row, 0, int32_t(grid.Rows) - 1))
					));
					break;
				case scene::ClothAnchorRegion::Edge:
					anchor.Particles = grid.Edge(EdgeOf(authored.Edge));
					break;
				case scene::ClothAnchorRegion::Corner:
					anchor.Particles.push_back(grid.Edge(EdgeOf(authored.Edge)).front());
					break;
				case scene::ClothAnchorRegion::All:
					for (uint32_t p = grid.First; p < grid.First + grid.Columns * grid.Rows; ++p)
						anchor.Particles.push_back(p);
					break;
				}
				const std::optional<CFrame> frame = TargetFrame(store, anchor.Target);
				for (const uint32_t p : anchor.Particles) {
					const Vector3 rest = state.System.Positions[p];
					anchor.Offsets.push_back(frame ? frame->PointToObjectSpace(rest) : rest);
				}
				state.Anchors.push_back(std::move(anchor));
			}
			// Tethers come with the first `Tune`, which knows each lattice's mode.
			state.Sewn = !seams.empty();
		}

		bool InSpringLattice(const GroupState &state, uint32_t particle) {
			for (const LatticeSlot &slot : state.Lattices)
				if (particle >= slot.Grid.First &&
					particle < slot.Grid.First + slot.Grid.Columns * slot.Grid.Rows)
					return slot.Mode == scene::ClothStretchMode::Spring;
			return false;
		}

		// Drops the tethers a sewn Fixed lattice reached into a Spring one with:
		// a Spring lattice is held by its springs alone.
		void UntetherSprings(GroupState &state) {
			auto &tethers = state.System.Tethers;
			tethers.erase(
				std::remove_if(
					tethers.begin(),
					tethers.end(),
					[&](const Link &tether) { return InSpringLattice(state, tether.B); }
				),
				tethers.end()
			);
		}

		// Tethers from every Fixed lattice's pinned (not merely pulled)
		// particles, loose by the most elastic Fixed lattice's stretch so they
		// never hold cloth tighter than its links would. Along the links when
		// lattices are sewn, since sewn rest shapes are not one flat sheet.
		void Retether(const ecs::Store &store, GroupState &state) {
			std::vector<uint32_t> held;
			for (const AnchorSlot &anchor : state.Anchors)
				if (anchor.Strength >= 1.0f &&
					state.Lattices[anchor.Lattice].Mode == scene::ClothStretchMode::Fixed)
					held.insert(held.end(), anchor.Particles.begin(), anchor.Particles.end());
			std::sort(held.begin(), held.end());
			held.erase(std::unique(held.begin(), held.end()), held.end());
			float slack = 0.0f;
			for (const LatticeSlot &slot : state.Lattices)
				if (slot.Mode == scene::ClothStretchMode::Fixed)
					if (const auto *row = store.Get<scene::ClothLattice>(slot.Entity))
						slack = std::max(slack, TetherSlack(row->Elasticity));
			state.System.Tether(held, slack, state.Sewn);
			UntetherSprings(state);
		}

		// Where each pinned particle is held this step: on its anchor's target,
		// or where a script's Pin left it.
		std::vector<LatticePin> PinsOf(const GroupState &state) {
			std::vector<LatticePin> pins;
			for (const Anchor &anchor : state.System.Anchors)
				if (anchor.Strength >= 1.0f) pins.push_back({anchor.Particle, anchor.Target});
			for (const auto &[particle, mass] : state.Pinned)
				pins.push_back({particle, state.System.Positions[particle]});
			return pins;
		}

		// Gives each lattice's links the rest lengths and compliances its
		// ClothLatticeTuning row asks for, in place, and rebuilds the tethers
		// when a lattice changed mode or a Fixed one changed its cell size.
		//
		// A Spring lattice's cells are its own cell size scaled by how far its
		// pins hold it stretched (PinnedStretch), every step. Its springs then
		// carry only what pulls on it beyond its pins (weight, wind, contact,
		// partial anchors), so a sheet whose corners are dragged out to three
		// times its size becomes a sheet of that size with every cell the
		// same, rather than one stretched hardest at its pins with its free
		// edges drawn in. Plasticity per link would keep that uneven stretch
		// as the new rest; following the pins keeps the grid even, cannot
		// creep under the sheet's own weight (the pins do not sag), and puts
		// the sheet back to its own size when its pins come back.
		void Tune(const ecs::Store &store, GroupState &state) {
			const std::vector<LatticePin> pins = PinsOf(state);
			bool retether = false;
			for (LatticeSlot &slot : state.Lattices) {
				const scene::ClothLattice *row = store.Get<scene::ClothLattice>(slot.Entity);
				if (row == nullptr) continue;
				const scene::ClothLatticeTuning *found = store.Get<scene::ClothLatticeTuning>(slot.Entity);
				const scene::ClothLatticeTuning tuning = found ? *found : scene::ClothLatticeTuning{};
				const deform::Lattice &grid = slot.Grid;
				const float width =
					tuning.CellWidth > 0.0f ? tuning.CellWidth : row->Width / float(grid.Columns - 1);
				const float height =
					tuning.CellHeight > 0.0f ? tuning.CellHeight : row->Height / float(grid.Rows - 1);
				const size_t count = size_t(grid.Columns) * grid.Rows;
				const core::Vector2 stretch = tuning.StretchMode == scene::ClothStretchMode::Spring
												  ? PinnedStretch(grid, pins, width, height)
												  : core::Vector2(1.0f, 1.0f);
				const LatticeMaterial material =
					tuning.StretchMode == scene::ClothStretchMode::Spring
						? SpringMaterial(
							  width * stretch.X,
							  height * stretch.Y,
							  count,
							  row->Mass,
							  tuning.StretchStrength,
							  tuning.ShearStrength,
							  tuning.BendStrength
						  )
						: FixedMaterial(width, height, count, row->Mass, row->Elasticity, row->Rigidity);
				if (slot.Tuned && material == slot.Material && tuning.StretchMode == slot.Mode) continue;
				const bool resized = material.CellWidth != slot.Material.CellWidth ||
									 material.CellHeight != slot.Material.CellHeight;
				if (!slot.Tuned || tuning.StretchMode != slot.Mode ||
					(resized && tuning.StretchMode == scene::ClothStretchMode::Fixed))
					retether = true;
				ApplyMaterial(state.System, grid, material);
				++state.Tuned;
				slot.Material = material;
				slot.Mode = tuning.StretchMode;
				slot.Tuned = true;
			}
			if (retether) Retether(store, state);
		}

		// Which particles colliders push: empty (all of them) unless a lattice
		// has CollideParticles off.
		void MaskCollisions(const ecs::Store &store, GroupState &state) {
			std::vector<uint8_t> &collides = state.System.Collides;
			collides.clear();
			for (const LatticeSlot &slot : state.Lattices) {
				const auto *tuning = store.Get<scene::ClothLatticeTuning>(slot.Entity);
				if (tuning == nullptr || tuning->CollideParticles) continue;
				if (collides.empty()) collides.assign(state.System.Count(), 1);
				std::fill_n(
					collides.begin() + slot.Grid.First, size_t(slot.Grid.Columns) * slot.Grid.Rows, 0
				);
			}
		}

		using detail::SpringDamper;

		std::vector<SpringDamper> SpringDampers(const ecs::Store &store, const GroupState &state) {
			std::vector<SpringDamper> dampers;
			for (const LatticeSlot &slot : state.Lattices) {
				if (slot.Mode != scene::ClothStretchMode::Spring) continue;
				const auto *tuning = store.Get<scene::ClothLatticeTuning>(slot.Entity);
				if (tuning == nullptr || !(tuning->SpringDamping > 0.0f)) continue;
				dampers.push_back({slot.Grid.FirstLink, slot.Grid.EndLink, tuning->SpringDamping});
			}
			return dampers;
		}

		// After a substep of `h`: takes the share 1 - e^(-rate h) of each
		// spring's stretching speed (its ends' relative velocity along it) off
		// its ends by their weights, so a stretched sheet settles instead of
		// ringing while its swinging and falling are left alone. Velocity is
		// position minus previous, so only the previous positions move.
		void DampSprings(ParticleSystem &system, std::span<const SpringDamper> dampers, float h) {
			std::vector<uint8_t> pinned(system.Count(), 0);
			for (const Anchor &anchor : system.Anchors)
				if (anchor.Strength >= 1.0f && anchor.Particle < pinned.size()) pinned[anchor.Particle] = 1;
			for (const SpringDamper &damper : dampers) {
				const float share = 1.0f - std::exp(-damper.RatePerSecond * h);
				for (uint32_t l = damper.FirstLink; l < damper.EndLink; ++l) {
					const Link &link = system.Links[l];
					if (link.Torn) continue;
					const float wa = pinned[link.A] ? 0.0f : system.InverseMasses[link.A];
					const float wb = pinned[link.B] ? 0.0f : system.InverseMasses[link.B];
					const float w = wa + wb;
					if (w == 0.0f) continue;
					const Vector3 d = system.Positions[link.B] - system.Positions[link.A];
					const float length = std::sqrt(d.MagnitudeSquared());
					if (length < 1e-9f) continue;
					const Vector3 along = d / length;
					const Vector3 relative = (system.Positions[link.B] - system.Previous[link.B]) -
											 (system.Positions[link.A] - system.Previous[link.A]);
					const Vector3 taken = along * (relative.Dot(along) * share / w);
					system.Previous[link.A] = system.Previous[link.A] - taken * wa;
					system.Previous[link.B] = system.Previous[link.B] + taken * wb;
				}
			}
		}

		// The non-trigger parts near the cloth as colliders, each with where it
		// was at the last step (`LastFrames`, updated here) so it is swept.
		// With `push`, each dynamic part's collider carries its mass so the
		// cloth can push it back; `bodies` gets each collider's part.
		void Collect(
			ecs::Store &store,
			GroupState &state,
			float margin,
			bool push,
			float friction,
			std::vector<Collider> &out,
			std::vector<ecs::Entity> &bodies,
			float dt
		) {
			bodies.clear();
			out.clear();
			std::map<uint64_t, CFrame> seen;
			if (state.System.Positions.empty()) return;
			Vector3 low = state.System.Positions[0], high = low;
			for (const Vector3 &p : state.System.Positions) {
				low = Vector3(std::min(low.X, p.X), std::min(low.Y, p.Y), std::min(low.Z, p.Z));
				high = Vector3(std::max(high.X, p.X), std::max(high.Y, p.Y), std::max(high.Z, p.Z));
			}
			low = low - Vector3(margin, margin, margin);
			high = high + Vector3(margin, margin, margin);
			const physics::PhysicsWorld *physicsWorld =
				push ? physics::PhysicsWorldOfRoot(store, ecs::NULL_ENTITY) : nullptr;
			store.Query<const scene::Transform, const scene::Collider, const scene::Bounds>().Each(
				[&](ecs::Entity entity,
					const scene::Transform &transform,
					const scene::Collider &collider,
					const scene::Bounds &bounds) {
					if (collider.Trigger) return;
					const Vector3 &c = transform.Frame.Position;
					const float r = std::sqrt(bounds.HalfExtent.MagnitudeSquared());
					// A part that was in reach last step is still swept from there.
					const auto last = state.LastFrames.find(entity.Id);
					const bool wasNear = last != state.LastFrames.end();
					// Tested over the box of where it was and where it is, so a part
					// that crossed the cloth this step is not missed.
					Vector3 lo = c, hi = c;
					if (wasNear) {
						const Vector3 &p = last->second.Position;
						lo = Vector3(std::min(lo.X, p.X), std::min(lo.Y, p.Y), std::min(lo.Z, p.Z));
						hi = Vector3(std::max(hi.X, p.X), std::max(hi.Y, p.Y), std::max(hi.Z, p.Z));
					}
					// Remembered within a sweep's reach of the cloth, so a fast part
					// arriving next step is swept from here.
					const float memory = r + SWEEP_REACH;
					if (!(c.X + memory < low.X || c.X - memory > high.X || c.Y + memory < low.Y ||
						  c.Y - memory > high.Y || c.Z + memory < low.Z || c.Z - memory > high.Z))
						seen[entity.Id] = transform.Frame;
					if (hi.X + r < low.X || lo.X - r > high.X || hi.Y + r < low.Y || lo.Y - r > high.Y ||
						hi.Z + r < low.Z || lo.Z - r > high.Z)
						return;
					Collider shape;
					shape.Frame = transform.Frame;
					if (wasNear && !detail::SameFrame(last->second, transform.Frame) &&
						!detail::Jumped(store, entity, last->second, transform.Frame, dt))
						shape.From = last->second;
					switch (collider.Shape) {
					case scene::ShapeKind::Sphere:
						shape.Shape = ColliderShape::Sphere;
						shape.Size = Vector3(collider.Extent.X, 0, 0);
						break;
					case scene::ShapeKind::Cylinder:
						// A capsule as wide as the cylinder, its caps inside the ends.
						shape.Shape = ColliderShape::Capsule;
						shape.Size = Vector3(
							collider.Extent.X, std::max(0.0f, collider.Extent.Y - collider.Extent.X), 0
						);
						break;
					default:
						shape.Shape = ColliderShape::Box;
						shape.Size = collider.Extent;
						break;
					}
					if (const scene::RigidBody *body = push ? store.Get<scene::RigidBody>(entity) : nullptr;
						body != nullptr && body->Kind == scene::BodyKind::Dynamic &&
						store.Has<scene::Simulated>(entity)) {
						// The mass the physics moves it with, which an impulse
						// is divided by. An anchored part (no `Simulated`) keeps
						// its authored kind but never moves, so it has none.
						shape.Mass = std::max(
							scene::MassOf(
								collider,
								*body,
								store.Get<scene::PhysicsProperties>(entity),
								scene::CollisionShapesOf(store)
							),
							1e-6f
						);
						// One joined to others turns with them, about a centre
						// that is not its own: left to the joints.
						shape.Turns = (collider.Shape == scene::ShapeKind::Box ||
									   collider.Shape == scene::ShapeKind::Sphere) &&
									  (physicsWorld == nullptr ||
									   physicsWorld->RigidAssemblyRoot(entity) == ecs::NULL_ENTITY);
					}
					// A part with its own friction meets the cloth with the mean of
					// the two (a slippery table, a grippy cup).
					if (const scene::PhysicsProperties *props = store.Get<scene::PhysicsProperties>(entity);
						props != nullptr && props->Custom)
						shape.Friction =
							std::sqrt(std::max(friction, 0.0f) * std::max(props->Friction, 0.0f));
					out.push_back(shape);
					bodies.push_back(entity);
				}
			);
			state.LastFrames.clear();
			for (auto &[id, frame] : seen)
				state.LastFrames.emplace(id, frame);
		}

		// The drawable sits at the particles' centre with the particles' own
		// extent and `margin` more, so the renderer's fit-to-bounds is the
		// identity.
		void
		PlaceDrawable(ecs::Store &store, const LatticeSlot &slot, const Vector3 *positions, float margin) {
			const uint32_t count = slot.Grid.Columns * slot.Grid.Rows;
			Vector3 low = positions[0], high = low;
			for (uint32_t i = 0; i < count; ++i) {
				const Vector3 &p = positions[i];
				low = Vector3(std::min(low.X, p.X), std::min(low.Y, p.Y), std::min(low.Z, p.Z));
				high = Vector3(std::max(high.X, p.X), std::max(high.Y, p.Y), std::max(high.Z, p.Z));
			}
			low = low - Vector3(margin, margin, margin);
			high = high + Vector3(margin, margin, margin);
			const Vector3 half = (high - low) * 0.5f;
			if (auto *transform = store.GetMutable<scene::Transform>(slot.Entity)) {
				if (auto *previous = store.GetMutable<scene::PreviousTransform>(slot.Entity))
					previous->Frame = transform->Frame;
				transform->Frame = CFrame((low + high) * 0.5f);
			}
			if (auto *bounds = store.GetMutable<scene::Bounds>(slot.Entity))
				bounds->HalfExtent =
					Vector3(std::max(half.X, 1e-3f), std::max(half.Y, 1e-3f), std::max(half.Z, 1e-3f));
		}

		// Draws each lattice; with `particles`, each particle as a sphere of
		// `thickness` too.
		void Publish(ecs::Store &store, GroupState &state, bool particles, float thickness) {
			std::vector<detail::ParticleLook> looks;
			if (particles) {
				const ParticleSystem &system = state.System;
				looks.assign(system.Count(), detail::ParticleLook::Free);
				for (size_t p = 0; p < system.Count(); ++p) {
					if (system.InverseMasses[p] == 0.0f)
						looks[p] = detail::ParticleLook::Pinned;
					else if (p < system.Touching.size() && system.Touching[p])
						looks[p] = detail::ParticleLook::Touching;
				}
				for (const Anchor &anchor : system.Anchors)
					if (anchor.Strength >= 1.0f && anchor.Particle < looks.size())
						looks[anchor.Particle] = detail::ParticleLook::Pinned;
			}
			for (LatticeSlot &slot : state.Lattices) {
				if (!store.Alive(slot.Entity)) continue;
				const deform::Lattice &grid = slot.Grid;
				const uint32_t count = grid.Columns * grid.Rows;
				const Vector3 *positions = state.System.Positions.data() + grid.First;

				// Drop triangles that lost an edge to a tear.
				bool indicesChanged = !slot.MeshBuilt || slot.DrewParticles != particles;
				slot.DrewParticles = particles;
				if (state.Torn != slot.TornSeen) {
					slot.TornSeen = state.Torn;
					slot.Drawn.clear();
					for (size_t t = 0; t < slot.TriangleLinks.size(); ++t) {
						bool whole = true;
						for (const uint32_t l : slot.TriangleLinks[t])
							if (l != UINT32_MAX && state.System.Links[l].Torn) whole = false;
						if (whole)
							slot.Drawn.insert(
								slot.Drawn.end(),
								grid.Triangles.begin() + long(t * 3),
								grid.Triangles.begin() + long(t * 3 + 3)
							);
					}
					indicesChanged = true;
				}

				// Two sheets of vertices, front and back, so both faces draw.
				std::vector<Vector3> doubled(size_t(count) * 2);
				for (uint32_t i = 0; i < count; ++i)
					doubled[i] = doubled[i + count] = positions[i];
				const auto *tuning = store.Get<scene::ClothLatticeTuning>(slot.Entity);
				const LatticeUVLayout layout = tuning && tuning->UVMode == scene::ClothUVMode::Unrolled
												   ? LatticeUVLayout::Unrolled
												   : LatticeUVLayout::Rest;
				// Rest UVs never change, so only a new mesh or a change of layout
				// writes them; Unrolled ones follow the cloth every draw.
				const bool writeUVs =
					indicesChanged || layout == LatticeUVLayout::Unrolled || layout != slot.DrawnUVs;
				std::vector<core::Vector2> uvs;
				if (writeUVs) {
					const std::vector<core::Vector2> sheet = LatticeUVs(
						std::span(positions, count),
						grid.Columns,
						grid.Rows,
						layout,
						tuning ? tuning->TextureScale : scene::ClothLatticeTuning{}.TextureScale
					);
					uvs.reserve(sheet.size() * 2);
					uvs.insert(uvs.end(), sheet.begin(), sheet.end());
					uvs.insert(uvs.end(), sheet.begin(), sheet.end());
				}
				slot.DrawnUVs = layout;
				if (indicesChanged) {
					scene::EditableMeshGeometry geometry;
					geometry.Positions = doubled;
					geometry.UVs = uvs;
					geometry.Normals.assign(doubled.size(), Vector3(0, 0, 1));
					// White and opaque (Alphas holds transparency, and a fully
					// transparent run is drawn flat and untextured): the lattice's
					// Color, Transparency and texture show through unchanged.
					geometry.Colours.assign(doubled.size(), core::Color3(1, 1, 1));
					geometry.Alphas.assign(doubled.size(), 0.0f);
					for (size_t i = 0; i < slot.Drawn.size(); i += 3) {
						const uint32_t a = slot.Drawn[i] - grid.First, b = slot.Drawn[i + 1] - grid.First,
									   c = slot.Drawn[i + 2] - grid.First;
						geometry.Indices.insert(geometry.Indices.end(), {a, b, c});
						geometry.Indices.insert(geometry.Indices.end(), {a + count, c + count, b + count});
					}
					if (particles)
						detail::AppendParticleSpheres(
							geometry,
							std::span(positions, count),
							std::span(looks.data() + grid.First, count),
							thickness
						);
					(void)scene::ReplaceEditableMesh(store, slot.Entity, std::move(geometry));
					slot.MeshBuilt = true;
				} else {
					// A mesh someone else cut is made again at the next draw.
					if (particles)
						slot.MeshBuilt = detail::MoveParticleSpheres(
							store,
							slot.Entity,
							doubled,
							std::span(positions, count),
							std::span(looks.data() + grid.First, count),
							thickness
						);
					else
						(void)scene::SetEditableVertexStream(
							store,
							slot.Entity,
							scene::EditableVertexStream::Position,
							std::as_bytes(std::span(doubled.data(), doubled.size()))
						);
					if (writeUVs)
						(void)scene::SetEditableVertexStream(
							store,
							slot.Entity,
							scene::EditableVertexStream::UV,
							std::as_bytes(std::span(uvs.data(), uvs.size())),
							0,
							uint32_t(uvs.size())
						);
				}
				// The spheres keep the normals they were made with.
				(void)scene::RecalculateEditableMeshNormals(store, slot.Entity, 0, count * 2);

				PlaceDrawable(store, slot, positions, particles ? thickness : 0.0f);
				if (auto *visual = store.GetMutable<scene::Visual>(slot.Entity)) {
					const core::Name name = scene::EditableMeshContentName(store, slot.Entity);
					if (visual->Mesh != name) visual->Mesh = name;
				}
			}
		}

		// One group's step, readied on the stepping thread. Its solve reads and
		// writes only the group's own state, so solves of several groups can
		// run side by side.
		struct PendingStep {
			GroupState *State = nullptr;
			Settings Solve;
			std::vector<Collider> Colliders;
			// The part behind each of `Colliders` that Collect found.
			std::vector<ecs::Entity> Parts;
			std::vector<SpringDamper> Dampers;
			bool ShowParticles = false;
			float Thickness = 0.0f;
			size_t Torn = 0;
		};

		void Solve(PendingStep &pending, float dt) {
			ParticleSystem &system = pending.State->System;
			ParticleSystem::SubstepHook damp;
			if (!pending.Dampers.empty())
				damp = [&](float h, float, float) { DampSprings(system, pending.Dampers, h); };
			pending.Torn = system.Step(dt, pending.Solve, pending.Colliders, damp);
		}

		// A part a group not yet finished may push, as a sphere round it.
		struct PushablePart {
			ecs::Entity Part;
			Vector3 Position;
			float Radius = 0.0f;
		};

		// Whether a push on one of `pushed` could reach the group: a part it
		// may gather as a collider, one its anchors follow, or any part at all
		// that may carry a collider of its ColliderGroup.
		bool MeetsPushed(
			const ecs::Store &store,
			ecs::Entity group,
			const GroupState &state,
			const scene::ClothGroup &row,
			std::span<const PushablePart> pushed
		) {
			if (pushed.empty()) return false;
			if (const auto *colliders = store.Get<scene::DeformColliderGroup>(group);
				colliders != nullptr && colliders->Group.IsValid())
				return true;
			auto among = [&](ecs::Entity e) {
				return std::any_of(pushed.begin(), pushed.end(), [&](const PushablePart &part) {
					return part.Part == e;
				});
			};
			for (const AnchorSlot &anchor : state.Anchors)
				for (ecs::Entity e = anchor.Target; e != ecs::NULL_ENTITY; e = store.ParentOf(e))
					if (among(e)) return true;
			if (!row.CollideWithParts) return false;
			const std::vector<Vector3> &positions = state.System.Positions;
			Vector3 low = positions[0], high = low;
			for (const Vector3 &p : positions) {
				low = Vector3(std::min(low.X, p.X), std::min(low.Y, p.Y), std::min(low.Z, p.Z));
				high = Vector3(std::max(high.X, p.X), std::max(high.Y, p.Y), std::max(high.Z, p.Z));
			}
			const float margin = PART_REACH + row.Thickness + SHOVE_REACH;
			return std::any_of(pushed.begin(), pushed.end(), [&](const PushablePart &part) {
				const auto last = state.LastFrames.find(part.Part.Id);
				const Vector3 &a = part.Position;
				const Vector3 &b = last != state.LastFrames.end() ? last->second.Position : a;
				const float r = part.Radius + margin;
				// Written so that a NaN counts as near.
				auto apart = [&](float low, float high, float from, float to) {
					return std::max(from, to) + r < low || std::min(from, to) - r > high;
				};
				return !(
					apart(low.X, high.X, a.X, b.X) || apart(low.Y, high.Y, a.Y, b.Y) ||
					apart(low.Z, high.Z, a.Z, b.Z)
				);
			});
		}

		// Gives a solved group's results to the scene: the parts it pushed are
		// pushed back, and with `present` its lattices are drawn. The groups of
		// `later`, readied before this one finished, remember those parts where
		// they are now.
		void Finish(ecs::Store &store, PendingStep &pending, std::span<PendingStep> later, bool present) {
			GroupState &state = *pending.State;
			// A tear rebuilds the tethers inside the solver, sewn paths included.
			if (pending.Torn > 0) UntetherSprings(state);
			state.Torn += pending.Torn;
			// What the cloth was pushed by, it pushes back, as an impulse only.
			const std::vector<Collider> &colliders = pending.Colliders;
			for (size_t c = 0; c < pending.Parts.size() && c < state.System.ColliderImpulses.size(); ++c) {
				const Collider &collider = colliders[c];
				if (collider.Mass <= 0.0f) continue;
				const bool told = state.System.ColliderImpulses[c].MagnitudeSquared() > 0.0f;
				const bool shoved =
					state.System.ColliderShoves[c].MagnitudeSquared() > 0.0f ||
					(collider.Turns && state.System.ColliderTurns[c] != glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
				if (!told && !shoved) continue;
				if (told && !physics::ApplyImpulse(store, pending.Parts[c], state.System.ColliderImpulses[c]))
					continue;
				if (told && collider.Turns)
					(void)physics::ApplyAngularImpulse(
						store, pending.Parts[c], state.System.ColliderSpins[c]
					);
				auto shift = [&](CFrame &frame) {
					const Vector3 at = frame.Position + state.System.ColliderShoves[c];
					frame = collider.Turns
								? CFrame(at, glm::normalize(state.System.ColliderTurns[c] * frame.Rotation()))
								: CFrame(at, frame.Rotation());
				};
				// And placed where the solver left it, so the overlap it resolved
				// stays resolved, and met there next step. The place adds no
				// speed: the impulse above is all the speed the cloth gave it.
				const ecs::Entity part = pending.Parts[c];
				if (const scene::Transform *placed = store.Get<scene::Transform>(part)) {
					CFrame moved = placed->Frame;
					shift(moved);
					(void)scene::BulkMoveTo(store, std::span(&part, 1), std::span(&moved, 1));
					for (const PendingStep &other : later)
						if (const auto seen = other.State->LastFrames.find(part.Id);
							seen != other.State->LastFrames.end())
							seen->second = store.Get<scene::Transform>(part)->Frame;
				}
				if (const auto last = state.LastFrames.find(part.Id); last != state.LastFrames.end())
					shift(last->second);
			}
			if (present) Publish(store, state, pending.ShowParticles, pending.Thickness);
		}

		// Whether an anchor or a deform collider takes its frame from a cloth
		// lattice or a point tracked on a mesh, either of which a finished
		// group may have just redrawn. Groups are then readied only after the
		// groups before them have finished.
		bool FollowsDrawnCloth(ecs::Store &store) {
			auto drawn = [&](ecs::Entity e) {
				return store.Get<scene::ClothLattice>(e) != nullptr ||
					   store.Get<scene::TrackedVertex>(e) != nullptr ||
					   store.Get<scene::TrackedTriangle>(e) != nullptr;
			};
			bool follows = false;
			store.Query<const scene::ClothAnchor>().Each([&](ecs::Entity, const scene::ClothAnchor &anchor) {
				follows = follows || drawn(anchor.Target);
			});
			store.Query<const scene::DeformCollider>().Each([&](ecs::Entity e,
																const scene::DeformCollider &) {
				follows = follows || drawn(store.ParentOf(e));
			});
			return follows;
		}

		// Whether a shape can pass between the group's particles where only the
		// CPU's face test (`CollideFaces`) holds it: one no wider round its
		// core than half a cell's diagonal, a ball or a rod (one 0.1 round over
		// cells 0.27 wide fell through on the device and stood on the CPU, 0.15
		// stood on both); or a box that fits inside a cell. A thin long box is
		// held by its edges.
		bool PassesBetween(const GroupState &state, std::span<const Collider> colliders, float thickness) {
			float across = 0.0f;
			for (const LatticeSlot &slot : state.Lattices)
				across = std::max(
					across,
					std::sqrt(
						slot.Material.CellWidth * slot.Material.CellWidth +
						slot.Material.CellHeight * slot.Material.CellHeight
					) * 0.5f
				);
			for (const Collider &collider : colliders) {
				float reach = INFINITY;
				switch (collider.Shape) {
				case ColliderShape::Sphere:
				case ColliderShape::Capsule:
					reach = collider.Size.X;
					break;
				case ColliderShape::Box:
					reach = std::sqrt(collider.Size.MagnitudeSquared());
					break;
				case ColliderShape::Plane:
					break;
				}
				if (reach + thickness < across) return true;
			}
			return false;
		}

		// Whether nothing but the picture depends on where the group's cloth
		// is, and the device's solver does all its settings ask.
		bool DeviceMaySolve(
			const ecs::Store &store,
			ecs::Entity group,
			const GroupState &state,
			const scene::ClothGroup &row,
			const Settings &settings,
			std::span<const Collider> colliders
		) {
			// A script reads or pins its particles, which must be this tick's.
			if (state.Asked || !state.Pinned.empty()) return false;
			// The device never tears a link, so TearLattice is never asked of it.
			if (state.Torn > 0 || settings.TearStretch > 0.0f) return false;
			// The device solves XPBD by colour, with no particle against particle.
			if (settings.Solver != SolverKind::XPBD || settings.SelfCollision) return false;
			// What it pushes decides the tick, which a frames-late answer cannot.
			if (row.PushParts) return false;
			// The device keeps links off shapes, but has no face test.
			if (settings.EdgeCollision && PassesBetween(state, colliders, settings.Thickness)) return false;
			// The device has no inertia block; one as it is made changes nothing.
			if (const auto *inertia = store.Get<scene::DeformInertia>(group);
				inertia != nullptr &&
				(inertia->WorldInertia < 1.0f || inertia->WorldSpeedLimit > 0.0f ||
				 inertia->WorldRotationLimit > 0.0f || inertia->ParticleSpeedLimit > 0.0f ||
				 inertia->TeleportDistance > 0.0f || inertia->TeleportRotation > 0.0f))
				return false;
			// Unrolled UVs follow the particles each draw; the device writes positions only.
			for (const LatticeSlot &slot : state.Lattices)
				if (const auto *tuning = store.Get<scene::ClothLatticeTuning>(slot.Entity);
					tuning != nullptr && tuning->UVMode != scene::ClothUVMode::Rest)
					return false;
			return true;
		}

		// Draws a group the device solves: its meshes are made once, and then
		// only their boxes follow, with room for what the particles did since
		// the device last said. The device places their particles' spheres too.
		void PresentDevice(
			ecs::Store &store,
			GroupState &state,
			const Settings &settings,
			bool particles,
			std::map<uint64_t, scene::DeviceClothPart> &parts
		) {
			if (std::any_of(state.Lattices.begin(), state.Lattices.end(), [&](const LatticeSlot &slot) {
					return !slot.MeshBuilt || slot.DrewParticles != particles ||
						   slot.DrawnUVs != LatticeUVLayout::Rest;
				}))
				Publish(store, state, particles, settings.Thickness);
			const float radius = particles ? std::max(settings.Thickness, 1e-3f) : 0.0f;
			for (const LatticeSlot &slot : state.Lattices) {
				if (!store.Alive(slot.Entity)) continue;
				PlaceDrawable(
					store,
					slot,
					state.System.Positions.data() + slot.Grid.First,
					detail::DEVICE_MARGIN + radius
				);
				parts[slot.Entity.Id] = {
					state.Device.Sheet, slot.Grid.First, slot.Grid.Columns * slot.Grid.Rows, radius
				};
			}
		}

		const LatticeSlot *FindSlot(const WorldState &world, ecs::Entity lattice, const GroupState *&group) {
			for (const auto &[id, state] : world.Groups) {
				for (const LatticeSlot &slot : state.Lattices) {
					if (slot.Entity == lattice) {
						group = &state;
						return &slot;
					}
				}
			}
			return nullptr;
		}
	}

	namespace {
		// What a group is made of, each sorted by entity.
		struct GroupPieces {
			std::vector<ecs::Entity> Lattices, Seams, Anchors;
		};

		GroupPieces PiecesOf(ecs::Store &store, ecs::Entity group) {
			GroupPieces pieces;
			store.EachDescendant(group, [&](ecs::Entity e) {
				if (store.Get<scene::ClothLattice>(e)) pieces.Lattices.push_back(e);
				if (store.Get<scene::ClothSeam>(e)) pieces.Seams.push_back(e);
				if (store.Get<scene::ClothAnchor>(e)) pieces.Anchors.push_back(e);
			});
			for (std::vector<ecs::Entity> *list : {&pieces.Lattices, &pieces.Seams, &pieces.Anchors})
				std::sort(list->begin(), list->end(), [](ecs::Entity a, ecs::Entity b) {
					return a.Id < b.Id;
				});
			return pieces;
		}

		// Moves this world's cloth with its origin. The lattices' own rows
		// are the scene's to move, after this (shifts run by owner's name), so
		// a group whose rows have not changed since it was built is told what
		// they will be and is not built again.
		void ShiftCloth(ecs::Store &store, const Vector3 &delta) {
			WorldState *world = WorldOf(store, false);
			if (world == nullptr) return;
			for (auto &[id, state] : world->Groups) {
				const ecs::Entity group{id};
				if (!store.Alive(group) || scene::HasOwnSpace(store, group)) continue;
				const auto [lattices, seams, anchors] = PiecesOf(store, group);
				if (SignatureOf(store, group, lattices, seams, anchors) == state.Signature)
					state.Signature = SignatureOf(store, group, lattices, seams, anchors, delta);
				state.System.Translate(delta);
				state.Device.Shift = state.Device.Shift + delta;
				for (AnchorSlot &anchor : state.Anchors) {
					if (anchor.Target == ecs::NULL_ENTITY) detail::MovePoints(anchor.Offsets, delta);
					detail::MovePoints(anchor.LastTargets, delta);
				}
				detail::MoveFrames(state.LastFrames, delta);
				detail::MoveFrames(state.LastColliderFrames, delta);
				detail::MoveFrame(state.Reference, delta);
			}
		}
	}

	namespace {
		// What one cloth step carries to its end, which may come in the soft
		// body step (`ClothHandoff.hpp`).
		struct ClothRun {
			std::vector<PendingStep> Pending;
			std::vector<PushablePart> Pushed;
			size_t Finished = 0;
			std::map<uint64_t, scene::DeviceClothPart> DeviceParts;
			size_t Sent = 0, Solvable = 0;
		};

		// The step's end: the device's groups handed on, and its counts.
		void EndCloth(ecs::Store &store, WorldState &world, ClothRun &run) {
			world.Solvable = run.Solvable;
			scene::SetDeviceCloth(store, std::move(run.DeviceParts));
			size_t particles = 0, links = 0;
			for (const PendingStep &step : run.Pending) {
				particles += step.State->System.Count();
				links += step.State->System.Links.size();
			}
			core::FrameGraph::Count(
				"cloth groups", core::ProfileCategory::Cloth, static_cast<double>(run.Pending.size())
			);
			core::FrameGraph::Count(
				"cloth groups on device", core::ProfileCategory::Cloth, static_cast<double>(run.Sent)
			);
			core::FrameGraph::Count(
				"cloth particles", core::ProfileCategory::Cloth, static_cast<double>(particles)
			);
			core::FrameGraph::Count("cloth links", core::ProfileCategory::Cloth, static_cast<double>(links));
		}
	}

	// `StepCloth`; with `leave`, its last solve may be left to the soft body
	// step that follows (`ClothHandoff.hpp`).
	static size_t StepClothRun(ecs::Store &store, float dt, bool present, bool leave) {
		// A cloth step left last tick, with no soft body step to take it.
		detail::FinishLeftCloth(store.Identity());
		WorldState &world = *WorldOf(store, true);
		std::vector<ecs::Entity> groups;
		store.Query<const scene::ClothGroup>().Each([&](ecs::Entity e, const scene::ClothGroup &) {
			groups.push_back(e);
		});
		std::sort(groups.begin(), groups.end(), [](ecs::Entity a, ecs::Entity b) { return a.Id < b.Id; });

		// Forget groups that are gone.
		for (auto it = world.Groups.begin(); it != world.Groups.end();) {
			const bool alive =
				std::any_of(groups.begin(), groups.end(), [&](ecs::Entity g) { return g.Id == it->first; });
			it = alive ? std::next(it) : world.Groups.erase(it);
		}

		// Groups are readied in turn and solved side by side, then finished in
		// turn. A group that the parts an earlier one pushes might meet is
		// readied only once that one has finished (`MeetsPushed`).
		const bool together = !FollowsDrawnCloth(store);
		const bool offered = present && scene::TakeDeviceClothOffer(store);
		const auto run = std::make_shared<ClothRun>();
		std::vector<PendingStep> &pending = run->Pending;
		std::vector<PushablePart> &pushed = run->Pushed;
		size_t &finished = run->Finished;
		std::map<uint64_t, scene::DeviceClothPart> &deviceParts = run->DeviceParts;
		size_t &sent = run->Sent, &solvable = run->Solvable;
		world.UsesDevice =
			offered && world.Solvable >= (world.UsesDevice ? DEVICE_PARTICLES / 2 : DEVICE_PARTICLES);
		for (scene::DeviceClothReturn &moved : scene::TakeDeviceClothReturns(store))
			if (const auto found = world.Groups.find(moved.Group); found != world.Groups.end())
				found->second.Device.Accept(found->second.System, std::move(moved));
		pending.reserve(groups.size());
		auto flush = [&] {
			pushed.clear();
			const size_t first = finished;
			if (first == pending.size()) return;
			{
				ENGINE_PROFILE_CAT("cloth solve", core::ProfileCategory::Cloth);
				parallel::Jobs::For(
					pending.size() - first,
					1,
					[&](size_t begin, size_t end) {
						for (size_t k = begin; k < end; ++k)
							Solve(pending[first + k], dt);
					},
					2
				);
			}
			ENGINE_PROFILE_CAT("cloth finish", core::ProfileCategory::Cloth);
			for (; finished < pending.size(); ++finished)
				Finish(store, pending[finished], std::span(pending).subspan(finished + 1), present);
		};
		for (const ecs::Entity group : groups) {
			const scene::ClothGroup settingsRow = *store.Get<scene::ClothGroup>(group);
			const auto [lattices, seams, anchors] = PiecesOf(store, group);

			GroupState &state = world.Groups[group.Id];
			const uint64_t signature = SignatureOf(store, group, lattices, seams, anchors);
			if (signature != state.Signature) {
				// Anchors are measured off their targets as it is built.
				if (!pushed.empty()) flush();
				ENGINE_PROFILE_CAT("cloth build", core::ProfileCategory::Cloth);
				Build(store, state, lattices, seams, anchors);
				state.Signature = signature;
			}
			if (!settingsRow.Enabled || state.System.Positions.empty()) {
				// Held still where it is, which only the device knows to the frame.
				if (state.Device.Sheet != nullptr && offered) {
					Settings held;
					held.Thickness = settingsRow.Thickness;
					PresentDevice(store, state, held, settingsRow.ShowParticles, deviceParts);
				} else if (state.Device.Sheet != nullptr) {
					Publish(store, state, false, settingsRow.Thickness);
					state.Device = {};
				}
				continue;
			}

			if (MeetsPushed(store, group, state, settingsRow, pushed)) flush();

			// Anchors follow their targets, from where they were last step.
			state.System.Anchors.clear();
			for (AnchorSlot &anchor : state.Anchors) {
				const std::optional<CFrame> frame = TargetFrame(store, anchor.Target);
				if (anchor.Target != ecs::NULL_ENTITY && !frame) {
					anchor.LastTargets.clear();
					continue;
				}
				const bool known = anchor.LastTargets.size() == anchor.Particles.size();
				anchor.LastTargets.resize(anchor.Particles.size());
				for (size_t k = 0; k < anchor.Particles.size(); ++k) {
					const Vector3 target =
						frame ? frame->PointToWorldSpace(anchor.Offsets[k]) : anchor.Offsets[k];
					Anchor pull{anchor.Particles[k], target, anchor.Strength, std::nullopt};
					if (known && !(anchor.LastTargets[k] == target)) pull.From = anchor.LastTargets[k];
					anchor.LastTargets[k] = target;
					state.System.Anchors.push_back(pull);
				}
			}
			// After the anchors, so a Spring lattice sizes itself to where its
			// pins are going this step.
			Tune(store, state);
			MaskCollisions(store, state);

			Settings settings;
			settings.Gravity = settingsRow.Gravity;
			settings.Wind = settingsRow.Wind;
			settings.WindDrag = settingsRow.WindDrag;
			settings.Damping = settingsRow.Damping;
			settings.Thickness = settingsRow.Thickness;
			settings.Friction = settingsRow.Friction;
			settings.Substeps = std::max<int>(1, settingsRow.Substeps);
			settings.Iterations = std::max<int>(1, settingsRow.Iterations);
			settings.SelfCollision = settingsRow.SelfCollision;
			settings.Solver = detail::SolverOf(settingsRow.Solver);
			settings.EdgeCollision = settingsRow.CollisionMode == scene::ClothCollisionMode::Edge;
			float tear = 0.0f;
			for (const LatticeSlot &slot : state.Lattices)
				if (const auto *row = store.Get<scene::ClothLattice>(slot.Entity);
					row && row->TearStretch > 1.0f)
					tear = tear == 0.0f ? row->TearStretch : std::min(tear, row->TearStretch);
			settings.TearStretch = tear;
			settings.TearLattice = true;
			// A sheet that pushes parts back has to stop them, however its
			// solver is getting on: nothing but the limit holds a fast brick.
			// Cloth that tears must get past it, and Spring cloth is its springs.
			if (settingsRow.PushParts && tear == 0.0f)
				for (const LatticeSlot &slot : state.Lattices) {
					const auto *row = store.Get<scene::ClothLattice>(slot.Entity);
					if (row == nullptr || slot.Mode == scene::ClothStretchMode::Spring) {
						settings.StretchLimit = 0.0f;
						break;
					}
					settings.StretchLimit = std::max(settings.StretchLimit, StretchLimit(row->Elasticity));
				}

			std::vector<Collider> colliders;
			std::vector<ecs::Entity> colliderParts;
			if (settingsRow.CollideWithParts) {
				ENGINE_PROFILE_CAT("cloth colliders", core::ProfileCategory::Cloth);
				Collect(
					store,
					state,
					PART_REACH + settingsRow.Thickness,
					settingsRow.PushParts,
					settingsRow.Friction,
					colliders,
					colliderParts,
					dt
				);
			} else
				colliders.clear();
			const scene::DeformColliderGroup *colliderGroup = store.Get<scene::DeformColliderGroup>(group);
			detail::AppendDeformColliders(
				store,
				group,
				colliderGroup ? colliderGroup->Group : core::Name(),
				state.LastColliderFrames,
				colliders
			);
			// The inertia block, against the first held anchor's target: what
			// the cloth hangs from.
			if (const scene::DeformInertia *inertia = store.Get<scene::DeformInertia>(group)) {
				std::optional<CFrame> reference;
				for (const AnchorSlot &anchor : state.Anchors)
					if (anchor.Target != ecs::NULL_ENTITY && anchor.Strength >= 1.0f)
						if ((reference = TargetFrame(store, anchor.Target))) break;
				if (reference) {
					const detail::InertiaOutcome outcome = detail::ApplyInertia(
						state.System, *inertia, state.Reference, *reference, dt, {}, settings
					);
					// A reset teleport rebuilds the group at its targets.
					if (outcome == detail::InertiaOutcome::Reset) {
						state.Signature = 0;
						continue;
					}
				} else {
					state.Reference.reset();
				}
			}
			state.Substep = dt / float(settings.Substeps);
			std::vector<SpringDamper> dampers = SpringDampers(store, state);
			const bool may =
				offered && together && DeviceMaySolve(store, group, state, settingsRow, settings, colliders);
			if (may) solvable += state.System.Count();
			if (may && world.UsesDevice &&
				state.Device.Send(group.Id, state.System, settings, state.Tuned, dampers, colliders, dt)) {
				PresentDevice(store, state, settings, settingsRow.ShowParticles, deviceParts);
				++sent;
				continue;
			}
			state.Device = {};
			for (size_t c = 0; c < colliderParts.size(); ++c)
				if (colliders[c].Mass > 0.0f) {
					const auto *bounds = store.Get<scene::Bounds>(colliderParts[c]);
					pushed.push_back(
						{colliderParts[c],
						 colliders[c].Frame.Position,
						 bounds ? bounds->HalfExtent.Magnitude() : INFINITY}
					);
				}
			detail::OfferStep(store, group, state.System, settings, colliders, dt);
			PendingStep &step = pending.emplace_back();
			step.State = &state;
			step.Solve = settings;
			step.Colliders = std::move(colliders);
			step.Parts = std::move(colliderParts);
			step.Dampers = std::move(dampers);
			step.ShowParticles = settingsRow.ShowParticles;
			step.Thickness = settingsRow.Thickness;
			if (!together) flush();
		}
		const size_t stepped = pending.size() + sent;
		if (leave && finished < pending.size()) {
			// Solved beside the soft bodies, and finished before any of them.
			detail::ClothHandoff handoff;
			handoff.Groups = pending.size() - finished;
			handoff.Solve = [run, first = finished, dt](size_t k) { Solve(run->Pending[first + k], dt); };
			handoff.Finish = [run, store = &store, world = &world, present] {
				ENGINE_PROFILE_CAT("cloth finish", core::ProfileCategory::Cloth);
				std::vector<PendingStep> &steps = run->Pending;
				for (; run->Finished < steps.size(); ++run->Finished)
					Finish(
						*store, steps[run->Finished], std::span(steps).subspan(run->Finished + 1), present
					);
				EndCloth(*store, *world, *run);
			};
			for (const PushablePart &part : pushed)
				handoff.Pushed.push_back({part.Part, part.Position, part.Radius});
			handoff.Shove = SHOVE_REACH;
			detail::LeaveCloth(store.Identity(), std::move(handoff));
			return stepped;
		}
		flush();
		EndCloth(store, world, *run);
		return stepped;
	}

	size_t StepCloth(ecs::Store &store, float dt, bool present) {
		return StepClothRun(store, dt, present, false);
	}

	namespace detail {
		ecs::Scheduler::System ClothSystemBody(bool present, bool leave) {
			return [present,
					leave,
					lease = std::make_shared<detail::WorldLease>(&ForgetClothWorld, &MoveClothWorld)](
					   ecs::Store &store
				   ) {
				lease->Note(store.Identity(), store.Time().Tick);
				(void)StepClothRun(store, store.Time().Delta, Presents(store, present), leave);
			};
		}
	}

	void RegisterClothSystem(ecs::Scheduler &scheduler, bool present) {
		if (scheduler.HasSystem("deform.cloth", ecs::Phase::Simulation)) return;
		(void)world::RegisterOriginShift("deform.cloth", ShiftCloth);
		// After physics has moved its bodies and scripts have moved theirs, so
		// cloth is swept against where parts went this tick, not last tick.
		scheduler.Add(
			"deform.cloth",
			ecs::Phase::Simulation,
			detail::ClothSystemBody(present, false),
			ecs::SystemOrder{{}, {}, {}, {"physics.simulation", "script-heartbeat"}}
		);
		scheduler.SetCategory("deform.cloth", core::ProfileCategory::Cloth);
	}

	std::optional<LatticeParticles> ParticlesOf(const ecs::Store &store, ecs::Entity lattice) {
		const WorldState *world = WorldOf(store, false);
		if (world == nullptr) return std::nullopt;
		const GroupState *group = nullptr;
		const LatticeSlot *slot = FindSlot(*world, lattice, group);
		if (slot == nullptr) return std::nullopt;
		const_cast<GroupState *>(group)->Asked = true;
		const auto &positions = group->System.Positions;
		return LatticeParticles{
			std::span(positions.data() + slot->Grid.First, size_t(slot->Grid.Columns) * slot->Grid.Rows),
			slot->Grid.Columns,
			slot->Grid.Rows,
		};
	}

	std::vector<core::Vector2> ParticleUVsOf(const ecs::Store &store, ecs::Entity lattice) {
		const std::optional<LatticeParticles> particles = ParticlesOf(store, lattice);
		if (!particles) return {};
		const auto *tuning = store.Get<scene::ClothLatticeTuning>(lattice);
		const bool unrolled = tuning && tuning->UVMode == scene::ClothUVMode::Unrolled;
		return LatticeUVs(
			particles->Positions,
			particles->Columns,
			particles->Rows,
			unrolled ? LatticeUVLayout::Unrolled : LatticeUVLayout::Rest,
			tuning ? tuning->TextureScale : scene::ClothLatticeTuning{}.TextureScale
		);
	}

	namespace {
		// The particle at column, row of `lattice`, in its group's system.
		GroupState *
		Particle(ecs::Store &store, ecs::Entity lattice, uint32_t column, uint32_t row, uint32_t &index) {
			WorldState *world = WorldOf(store, false);
			if (world == nullptr) return nullptr;
			const GroupState *group = nullptr;
			const LatticeSlot *slot = FindSlot(*world, lattice, group);
			if (slot == nullptr || column >= slot->Grid.Columns || row >= slot->Grid.Rows) return nullptr;
			index = slot->Grid.Particle(column, row);
			const_cast<GroupState *>(group)->Asked = true;
			return const_cast<GroupState *>(group);
		}
	}

	bool
	Push(ecs::Store &store, ecs::Entity lattice, uint32_t column, uint32_t row, const Vector3 &velocity) {
		uint32_t index = 0;
		GroupState *group = Particle(store, lattice, column, row, index);
		if (group == nullptr || group->System.InverseMasses[index] == 0.0f) return false;
		group->System.Previous[index] = group->System.Previous[index] - velocity * group->Substep;
		return true;
	}

	bool
	Place(ecs::Store &store, ecs::Entity lattice, uint32_t column, uint32_t row, const Vector3 &position) {
		uint32_t index = 0;
		GroupState *group = Particle(store, lattice, column, row, index);
		if (group == nullptr) return false;
		group->System.Positions[index] = group->System.Previous[index] = position;
		return true;
	}

	namespace {
		// The slot for `lattice` and its group, writable.
		LatticeSlot *MutableSlot(const ecs::Store &store, ecs::Entity lattice, GroupState *&group) {
			WorldState *world = WorldOf(store, false);
			if (world == nullptr) return nullptr;
			const GroupState *found = nullptr;
			const LatticeSlot *slot = FindSlot(*world, lattice, found);
			group = const_cast<GroupState *>(found);
			if (group != nullptr) group->Asked = true;
			return const_cast<LatticeSlot *>(slot);
		}

		bool Inside(const deform::Lattice &grid, const Link &link) {
			const uint32_t end = grid.First + grid.Columns * grid.Rows;
			return link.A >= grid.First && link.A < end && link.B >= grid.First && link.B < end;
		}

		// What a script counts as torn: a cell side, not the Shear and Bend
		// links that go with it.
		bool TornSide(const Link &link) {
			return link.Torn && (link.Kind == LinkKind::Stretch || link.Kind == LinkKind::Seam);
		}
	}

	std::optional<Vector3>
	ParticleVelocity(const ecs::Store &store, ecs::Entity lattice, uint32_t column, uint32_t row) {
		GroupState *group = nullptr;
		const LatticeSlot *slot = MutableSlot(store, lattice, group);
		if (slot == nullptr || column >= slot->Grid.Columns || row >= slot->Grid.Rows) return std::nullopt;
		const uint32_t index = slot->Grid.Particle(column, row);
		return (group->System.Positions[index] - group->System.Previous[index]) / group->Substep;
	}

	std::optional<NearestParticle>
	FindNearestParticle(const ecs::Store &store, ecs::Entity lattice, const Vector3 &point) {
		GroupState *group = nullptr;
		const LatticeSlot *slot = MutableSlot(store, lattice, group);
		if (slot == nullptr || slot->Grid.Columns * slot->Grid.Rows == 0) return std::nullopt;
		NearestParticle best;
		float bestSquared = INFINITY;
		for (uint32_t r = 0; r < slot->Grid.Rows; ++r)
			for (uint32_t c = 0; c < slot->Grid.Columns; ++c) {
				const float d =
					(group->System.Positions[slot->Grid.Particle(c, r)] - point).MagnitudeSquared();
				if (d < bestSquared) {
					bestSquared = d;
					best.Column = c;
					best.Row = r;
				}
			}
		best.Distance = std::sqrt(bestSquared);
		return best;
	}

	bool Pin(ecs::Store &store, ecs::Entity lattice, uint32_t column, uint32_t row, bool pinned) {
		uint32_t index = 0;
		GroupState *group = Particle(store, lattice, column, row, index);
		if (group == nullptr) return false;
		auto &masses = group->System.InverseMasses;
		const auto held = group->Pinned.find(index);
		if (pinned && held == group->Pinned.end()) {
			group->Pinned[index] = masses[index];
			masses[index] = 0.0f;
			group->System.Previous[index] = group->System.Positions[index];
		} else if (!pinned && held != group->Pinned.end()) {
			masses[index] = held->second;
			group->Pinned.erase(held);
		}
		return true;
	}

	size_t TornLinks(const ecs::Store &store, ecs::Entity lattice) {
		GroupState *group = nullptr;
		const LatticeSlot *slot = MutableSlot(store, lattice, group);
		if (slot == nullptr) return 0;
		size_t torn = 0;
		for (const Link &link : group->System.Links)
			torn += TornSide(link) && Inside(slot->Grid, link) ? 1 : 0;
		return torn;
	}

	std::vector<Link> LinksOf(const ecs::Store &store, ecs::Entity lattice) {
		GroupState *group = nullptr;
		const LatticeSlot *slot = MutableSlot(store, lattice, group);
		if (slot == nullptr) return {};
		std::vector<Link> links;
		for (Link link : group->System.Links) {
			if (!Inside(slot->Grid, link)) continue;
			link.A -= slot->Grid.First;
			link.B -= slot->Grid.First;
			links.push_back(link);
		}
		return links;
	}

	size_t Mend(ecs::Store &store, ecs::Entity lattice) {
		GroupState *group = nullptr;
		LatticeSlot *slot = MutableSlot(store, lattice, group);
		if (slot == nullptr) return 0;
		size_t mended = 0;
		bool any = false;
		for (Link &link : group->System.Links) {
			if (!link.Torn || !Inside(slot->Grid, link)) continue;
			mended += TornSide(link) ? 1 : 0;
			link.Torn = false;
			any = true;
		}
		if (any) slot->TornSeen = SIZE_MAX;
		return mended;
	}

	bool ResetCloth(ecs::Store &store, ecs::Entity groupOrLattice) {
		WorldState *world = WorldOf(store, false);
		if (world == nullptr) return false;
		if (store.Get<scene::ClothGroup>(groupOrLattice) != nullptr)
			return world->Groups.erase(groupOrLattice.Id) > 0;
		for (auto it = world->Groups.begin(); it != world->Groups.end(); ++it)
			for (const LatticeSlot &slot : it->second.Lattices)
				if (slot.Entity == groupOrLattice) {
					world->Groups.erase(it);
					return true;
				}
		return false;
	}

	void ForgetCloth(const ecs::Store &store) {
		ForgetClothWorld(store.Identity());
	}
}
