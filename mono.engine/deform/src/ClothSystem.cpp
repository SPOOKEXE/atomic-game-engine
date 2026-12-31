// See `engine/deform/ClothSystem.hpp`.

#include "Bounciness.hpp"
#include "ClothEnergy.hpp"
#include "ClothHandoff.hpp"
#include "ClothIslands.hpp"
#include "DeformColliders.hpp"
#include "DeviceGroup.hpp"
#include "Inertia.hpp"
#include "OriginShift.hpp"
#include "PartColliders.hpp"
#include "ParticleView.hpp"
#include "StepCapture.hpp"
#include "StepEnergy.hpp"
#include "WorldLease.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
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
#include <engine/scene/editable/EditableMeshMotion.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/scene/streaming/WorldOrigin.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>

namespace engine::deform {

	namespace {
		// How far past the cloth and its thickness parts are gathered.
		constexpr float PART_REACH = 2.0f;

		// How far in a step one cloth may shove a part toward another that is
		// solved beside it. One shoved further is met a step late.
		constexpr float SHOVE_REACH = 4.0f;

		// Seconds a free piece of torn cloth lies under `STILL_SPEED` before
		// it sleeps (cloth-pieces.md PS13).
		constexpr float CLOTH_SLEEP_AFTER = 0.5f;

		// Off only while a test compares a world against one that sleeps
		// (`SetClothSleep`).
		std::atomic<bool> &SleepOn() {
			static std::atomic<bool> on{true};
			return on;
		}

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
			// Whether the last draw tinted the sheets by stress (`ShowStress`).
			bool DrewStress = false;
			// The UV layout the mesh was last drawn with.
			LatticeUVLayout DrawnUVs = LatticeUVLayout::Rest;
			// What `Tune` last gave its links; Tuned is false until the first.
			LatticeMaterial Material;
			scene::ClothStretchMode Mode = scene::ClothStretchMode::Fixed;
			// The MaxStretch its links' caps were last set from.
			float MaxStretch = 0.0f;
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
			// Each carried part's way into the cloth as the last step left it
			// (`Collider::Approach` and `Leaving`), by entity.
			std::map<uint64_t, std::pair<Vector3, bool>> Ways;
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
			// Times a script or an origin shift moved, pinned or mended its
			// particles, and the count its last metered step saw.
			uint64_t Edits = 0;
			uint64_t EditsSeen = 0;
			// `Edits` as its sleepers last saw it: a write since wakes them.
			uint64_t SleepEdits = 0;
			// Its step's energy while `test.cloth-energy` is armed, else null.
			std::unique_ptr<detail::StepEnergy> Energy;
		};

		// The device's solve costs the host about half a millisecond however
		// little cloth there is, which is what this many particles cost here
		// (`just bench suite.engine.render.bench.device-cloth`). Cloth already there stays until the
		// world has half as much.
		constexpr size_t DEVICE_PARTICLES = 1024;

		struct WorldState {
			std::map<uint64_t, GroupState> Groups;
			// Particles the device could have solved at the last step.
			size_t Solvable = 0;
			bool UsesDevice = false;
			// The last step's islands, whose lists the next step rebuilds.
			detail::Islands Islands;
			// Each part a group could push at the last step, by entity: its
			// speed as the cloth finished with it, so the next step knows what
			// the scene gave it since (`Collider::Gained`).
			std::map<uint64_t, Vector3> LeftSpeeds;
#if ENGINE_TEST_HOOKS
			// The last step's islands, kept while `test.cloth-islands` is armed.
			std::optional<ClothIslandRecord> Record;
			// The last step's energy, kept while `test.cloth-energy` is armed.
			std::optional<ClothEnergyRecord> EnergyRecord;
#endif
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

		// What a lattice steps with: its own settings or its fabric's
		// (`scene::ClothMaterialOf`), the defaults for a missing row.
		scene::ClothMaterial MaterialOf(const ecs::Store &store, ecs::Entity lattice) {
			const auto *row = store.Get<scene::ClothLattice>(lattice);
			const auto *tuning = store.Get<scene::ClothLatticeTuning>(lattice);
			return scene::ClothMaterialOf(
				row ? *row : scene::ClothLattice{}, tuning ? *tuning : scene::ClothLatticeTuning{}
			);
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
				const scene::ClothMaterial material = MaterialOf(store, e);
				shape.Elasticity = material.Elasticity;
				shape.Rigidity = material.Rigidity;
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
			// Lattices sewn together are one piece from the start.
			state.System.FindPieces();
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
				if (slot.Mode == scene::ClothStretchMode::Fixed &&
					store.Has<scene::ClothLattice>(slot.Entity))
					slack = std::max(slack, TetherSlack(MaterialOf(store, slot.Entity).Elasticity));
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

		// Gives each link of a lattice with a MaxStretch its elastic cap
		// (`ElasticCap`) from its rest and compliance as `Tune` left them,
		// or leaves `LinkCaps` empty when no lattice has one, so a group
		// without steps to the same bits.
		void CapSpringLinks(GroupState &state) {
			ParticleSystem &system = state.System;
			system.LinkCaps.clear();
			for (const LatticeSlot &slot : state.Lattices) {
				if (!(slot.MaxStretch > 1.0f)) continue;
				if (system.LinkCaps.empty()) system.LinkCaps.assign(system.Links.size(), {});
				for (uint32_t l = slot.Grid.FirstLink; l < slot.Grid.EndLink; ++l)
					system.LinkCaps[l] = ElasticCap(system.Links[l], slot.MaxStretch);
			}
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
			bool retether = false, recap = false;
			for (LatticeSlot &slot : state.Lattices) {
				const scene::ClothLattice *row = store.Get<scene::ClothLattice>(slot.Entity);
				if (row == nullptr) continue;
				const scene::ClothLatticeTuning *found = store.Get<scene::ClothLatticeTuning>(slot.Entity);
				const scene::ClothLatticeTuning tuning = found ? *found : scene::ClothLatticeTuning{};
				const scene::ClothMaterial authored = scene::ClothMaterialOf(*row, tuning);
				const scene::ClothStretchMode mode = authored.StretchMode;
				const deform::Lattice &grid = slot.Grid;
				const float width =
					tuning.CellWidth > 0.0f ? tuning.CellWidth : row->Width / float(grid.Columns - 1);
				const float height =
					tuning.CellHeight > 0.0f ? tuning.CellHeight : row->Height / float(grid.Rows - 1);
				const size_t count = size_t(grid.Columns) * grid.Rows;
				const core::Vector2 stretch = mode == scene::ClothStretchMode::Spring
												  ? PinnedStretch(grid, pins, width, height)
												  : core::Vector2(1.0f, 1.0f);
				const LatticeMaterial material =
					mode == scene::ClothStretchMode::Spring
						? SpringMaterial(
							  width * stretch.X,
							  height * stretch.Y,
							  count,
							  row->Mass,
							  authored.StretchStrength,
							  tuning.ShearStrength,
							  tuning.BendStrength
						  )
						: FixedMaterial(
							  width, height, count, row->Mass, authored.Elasticity, authored.Rigidity
						  );
				const float most = mode == scene::ClothStretchMode::Spring ? authored.MaxStretch : 0.0f;
				if (slot.Tuned && material == slot.Material && mode == slot.Mode && most == slot.MaxStretch)
					continue;
				// A Fixed lattice's tethers are loose by its Elasticity, which
				// only a fabric changes without a rebuild.
				if (!slot.Tuned || mode != slot.Mode ||
					(mode == scene::ClothStretchMode::Fixed && !(material == slot.Material)))
					retether = true;
				ApplyMaterial(state.System, grid, material);
				++state.Tuned;
				slot.Material = material;
				slot.Mode = mode;
				slot.MaxStretch = most;
				slot.Tuned = true;
				recap = true;
			}
			if (retether) Retether(store, state);
			if (recap) CapSpringLinks(state);
		}

		// Which particles colliders push: empty (all of them) unless a lattice
		// has CollideParticles off or a particle was dropped.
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
			const std::vector<uint8_t> &dropped = state.System.Dropped;
			if (dropped.empty()) return;
			if (collides.empty()) collides.assign(state.System.Count(), 1);
			for (size_t p = 0; p < dropped.size(); ++p)
				if (dropped[p]) collides[p] = 0;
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
			const std::vector<uint8_t> pinned = detail::PinnedBy(system);
			// With the meter on, what it takes is counted as a loss.
			const double before = system.Energy != nullptr ? detail::KineticEnergy(system, pinned, h) : 0.0;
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
			if (system.Energy != nullptr) [[unlikely]]
				system.Energy->Springs += before - detail::KineticEnergy(system, pinned, h);
		}

		// Puts a dashpot of damping ratio `ratio` on each link of the group's
		// Spring lattices (cloth-remake.md S14, VBD only), or none at 0: its seconds
		// twice the ratio times the root of the link's mass (its ends'
		// reduced) over its stiffness, so a stiff sheet or a light one is as
		// dead as a soft heavy one at the same Bounciness.
		void DampSpringLinks(GroupState &state, float ratio) {
			ParticleSystem &system = state.System;
			system.LinkDampings.clear();
			if (!(ratio > 0.0f)) return;
			system.LinkDampings.assign(system.Links.size(), 0.0f);
			for (const LatticeSlot &slot : state.Lattices) {
				if (slot.Mode != scene::ClothStretchMode::Spring) continue;
				for (uint32_t l = slot.Grid.FirstLink; l < slot.Grid.EndLink; ++l) {
					const Link &link = system.Links[l];
					const float w = system.InverseMasses[link.A] + system.InverseMasses[link.B];
					if (w > 0.0f && link.Compliance > 0.0f)
						system.LinkDampings[l] = 2.0f * ratio * std::sqrt(link.Compliance / w);
				}
			}
		}

		// The corners of the box round a lattice's particles.
		struct Extent {
			Vector3 Low, High;
		};

		Extent ExtentOf(std::span<const Vector3> positions) {
			Vector3 low = positions[0], high = low;
			for (const Vector3 &p : positions) {
				low = Vector3(std::min(low.X, p.X), std::min(low.Y, p.Y), std::min(low.Z, p.Z));
				high = Vector3(std::max(high.X, p.X), std::max(high.Y, p.Y), std::max(high.Z, p.Z));
			}
			return {low, high};
		}

		// The drawable sits at the particles' centre with the particles' own
		// extent and `margin` more, so the renderer's fit-to-bounds is the
		// identity.
		void PlaceDrawable(ecs::Store &store, const LatticeSlot &slot, const Extent &extent, float margin) {
			const Vector3 low = extent.Low - Vector3(margin, margin, margin);
			const Vector3 high = extent.High + Vector3(margin, margin, margin);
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

		// The stretch a group's links tear past: the smallest TearStretch over
		// 1 among its lattices, or 0 when none tears.
		float TearStretchOf(const ecs::Store &store, const GroupState &state) {
			float tear = 0.0f;
			for (const LatticeSlot &slot : state.Lattices) {
				if (!store.Has<scene::ClothLattice>(slot.Entity)) continue;
				const float own = MaterialOf(store, slot.Entity).TearStretch;
				if (own > 1.0f) tear = tear == 0.0f ? own : std::min(tear, own);
			}
			return tear;
		}

		// The stretch a link of `slot` may take before `ShowStress` draws it
		// red: the group's TearStretch when it tears, else the lattice's
		// MaxStretch when set, else twice its rest.
		float TintLimit(const LatticeSlot &slot, float tear) {
			if (tear > 0.0f) return tear;
			return slot.MaxStretch > 1.0f ? slot.MaxStretch : 2.0f;
		}

		// Each particle's most stretched whole link in `state`, as `StretchOf`
		// reads one: its length over Rest times the group's TearStretch, or
		// over Rest when none tears. With `tints`, each particle's largest
		// strain past rest over the strain `TintLimit` allows, from the same
		// links: (length / Rest - 1) / (limit - 1), 0 at rest and under, 1 at
		// the limit, the share `StressTint` paints.
		std::vector<float> ParticleStretches(
			const ecs::Store &store, const GroupState &state, std::vector<float> *tints = nullptr
		) {
			const ParticleSystem &system = state.System;
			const float tear = TearStretchOf(store, state);
			const float limit = tear > 0.0f ? tear : 1.0f;
			std::vector<float> most(system.Positions.size(), 0.0f);
			// Each particle's allowed strain (limit - 1), by its lattice.
			std::vector<float> allowed;
			if (tints != nullptr) {
				tints->assign(system.Positions.size(), 0.0f);
				allowed.assign(system.Positions.size(), 1.0f);
				for (const LatticeSlot &slot : state.Lattices) {
					const uint32_t end = std::min<uint32_t>(
						slot.Grid.First + slot.Grid.Columns * slot.Grid.Rows, uint32_t(allowed.size())
					);
					std::fill(
						allowed.begin() + slot.Grid.First, allowed.begin() + end, TintLimit(slot, tear) - 1.0f
					);
				}
			}
			for (const Link &link : system.Links) {
				if (link.Torn || link.Kind == LinkKind::Tether || !(link.Rest > 0.0f)) continue;
				const float length = (system.Positions[link.B] - system.Positions[link.A]).Magnitude();
				const float share = length / (link.Rest * limit);
				most[link.A] = std::max(most[link.A], share);
				most[link.B] = std::max(most[link.B], share);
				if (tints == nullptr) continue;
				// A seam between two lattices takes the stricter of their limits.
				const float strain = (length / link.Rest - 1.0f) / std::min(allowed[link.A], allowed[link.B]);
				(*tints)[link.A] = std::max((*tints)[link.A], strain);
				(*tints)[link.B] = std::max((*tints)[link.B], strain);
			}
			return most;
		}

		// A strain share's tint for `ShowStress` (`ParticleStretches`'
		// `tints`), as an EditableMesh Colour record (red, green, blue,
		// transparency): white at 0 and under, ShowParticles' pinned red at 1
		// and past it.
		std::array<float, 4> StressTint(float share) {
			const float t = share > 0.0f ? std::min(share, 1.0f) : 0.0f;
			const core::Color3 red = detail::Colour(detail::ParticleLook::Pinned);
			const float rest = 1.0f - t;
			return {rest + red.R * t, rest + red.G * t, rest + red.B * t, 0.0f};
		}

		// How each particle of `system` is drawn as a sphere.
		std::vector<detail::ParticleLook> LooksOf(const ParticleSystem &system) {
			std::vector<detail::ParticleLook> looks(system.Count(), detail::ParticleLook::Free);
			for (size_t p = 0; p < system.Count(); ++p) {
				// A dropped particle's inverse mass is 0 too, but it is no pin.
				if (!system.Dropped.empty() && system.Dropped[p])
					looks[p] = detail::ParticleLook::Gone;
				else if (system.InverseMasses[p] == 0.0f)
					looks[p] = detail::ParticleLook::Pinned;
				else if (p < system.Touching.size() && system.Touching[p])
					looks[p] = detail::ParticleLook::Touching;
			}
			for (const Anchor &anchor : system.Anchors)
				if (anchor.Strength >= 1.0f && anchor.Particle < looks.size())
					looks[anchor.Particle] = detail::ParticleLook::Pinned;
			return looks;
		}

		// A lattice's next drawing, worked out where its group is solved.
		// `Publish` takes it when the lattice was only moved, and else, or when
		// something wrote the mesh meanwhile, draws from the start.
		struct Picture {
			scene::EditableMeshMotion Motion;
			// The colours the mesh wears, which a pin or its release changes.
			core::SharedArray<core::Color3> Colours;
			Extent Box;
		};

		// Shares with a picture for each lattice what drawing it reads. On the
		// thread that owns the store.
		std::vector<Picture> BeginPictures(const ecs::Store &store, const GroupState &state) {
			std::vector<Picture> pictures(state.Lattices.size());
			for (size_t l = 0; l < pictures.size(); ++l) {
				const ecs::Entity entity = state.Lattices[l].Entity;
				if (!state.Lattices[l].MeshBuilt || !store.Alive(entity)) continue;
				if (scene::BeginEditableMeshMotion(store, entity, pictures[l].Motion))
					pictures[l].Colours = store.Get<scene::EditableMesh>(entity)->Colours;
			}
			return pictures;
		}

		// Works out the pictures of a group just solved: both sheets of each
		// lattice moved to its particles, the spheres with `particles`, the
		// sheets' normals and the box. Reads no store.
		void
		WorkPictures(const GroupState &state, std::span<Picture> pictures, bool particles, float thickness) {
			std::vector<detail::ParticleLook> looks;
			if (particles) looks = LooksOf(state.System);
			for (size_t l = 0; l < pictures.size(); ++l) {
				Picture &picture = pictures[l];
				const deform::Lattice &grid = state.Lattices[l].Grid;
				const uint32_t count = grid.Columns * grid.Rows;
				const std::span<const Vector3> positions =
					std::span(state.System.Positions).subspan(grid.First, count);
				const size_t drawn = picture.Motion.OldPositions.size();
				if (drawn == 0) continue;
				std::vector<Vector3> next;
				next.reserve(drawn);
				next.insert(next.end(), positions.begin(), positions.end());
				next.insert(next.end(), positions.begin(), positions.end());
				if (particles && !detail::SpherePositions(
									 next,
									 drawn,
									 picture.Colours.Read(),
									 positions,
									 std::span(looks).subspan(grid.First, count),
									 thickness
								 ))
					continue;
				if (scene::WorkEditableMeshMotion(picture.Motion, std::move(next), count * 2))
					picture.Box = ExtentOf(positions);
			}
		}

		// Draws each lattice; with `particles`, each particle as a sphere of
		// `thickness` too, and with `stress` its sheets tinted by each
		// particle's strain share (`StressTint`). Off, no colour is written
		// but the one white write that clears a tint drawn before. A lattice
		// with a worked picture in `pictures` takes that.
		void Publish(
			ecs::Store &store,
			GroupState &state,
			bool particles,
			float thickness,
			bool stress,
			std::span<Picture> pictures = {}
		) {
			std::vector<float> shares;
			if (stress) (void)ParticleStretches(store, state, &shares);
			std::vector<detail::ParticleLook> looks;
			// Every lattice of the group may take its picture and need none.
			const auto look = [&]() -> const std::vector<detail::ParticleLook> & {
				if (looks.empty()) looks = LooksOf(state.System);
				return looks;
			};
			const auto show = [&](const LatticeSlot &slot, const Extent &extent) {
				PlaceDrawable(store, slot, extent, particles ? thickness : 0.0f);
				if (auto *visual = store.GetMutable<scene::Visual>(slot.Entity)) {
					const core::Name name = scene::EditableMeshContentName(store, slot.Entity);
					if (visual->Mesh != name) visual->Mesh = name;
				}
			};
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

				const auto *tuning = store.Get<scene::ClothLatticeTuning>(slot.Entity);
				const LatticeUVLayout layout = tuning && tuning->UVMode == scene::ClothUVMode::Unrolled
												   ? LatticeUVLayout::Unrolled
												   : LatticeUVLayout::Rest;
				// Rest UVs never change, so only a new mesh or a change of layout
				// writes them; Unrolled ones follow the cloth every draw.
				const bool writeUVs =
					indicesChanged || layout == LatticeUVLayout::Unrolled || layout != slot.DrawnUVs;
				if (const size_t at = size_t(&slot - state.Lattices.data());
					at < pictures.size() && !writeUVs && !stress && !slot.DrewStress &&
					scene::CommitEditableMeshMotion(store, slot.Entity, pictures[at].Motion)) {
					show(slot, pictures[at].Box);
					continue;
				}
				// Two sheets of vertices, front and back, so both faces draw.
				std::vector<Vector3> doubled(size_t(count) * 2);
				for (uint32_t i = 0; i < count; ++i)
					doubled[i] = doubled[i + count] = positions[i];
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
				// Both sheets of a vertex take its particle's tint.
				std::vector<std::array<float, 4>> tint;
				if (stress) {
					tint.resize(size_t(count) * 2);
					for (uint32_t i = 0; i < count; ++i)
						tint[i] = tint[i + count] = StressTint(shares[grid.First + i]);
				}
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
					for (size_t v = 0; v < tint.size(); ++v)
						geometry.Colours[v] = core::Color3(tint[v][0], tint[v][1], tint[v][2]);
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
							std::span(look().data() + grid.First, count),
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
							std::span(look().data() + grid.First, count),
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
					// A tint turned off goes back to the white a new mesh has.
					if (!stress && slot.DrewStress) tint.assign(size_t(count) * 2, {1.0f, 1.0f, 1.0f, 0.0f});
					if (!tint.empty())
						(void)scene::SetEditableVertexStream(
							store,
							slot.Entity,
							scene::EditableVertexStream::Colour,
							std::as_bytes(std::span(tint.data(), tint.size())),
							0,
							uint32_t(tint.size())
						);
				}
				slot.DrewStress = stress;
				// The spheres keep the normals they were made with.
				(void)scene::RecalculateEditableMeshNormals(store, slot.Entity, 0, count * 2);

				show(slot, ExtentOf(std::span(positions, count)));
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
			bool ShowStress = false;
			float Thickness = 0.0f;
			// One for each lattice when the step is drawn, else none.
			std::vector<Picture> Pictures;
			size_t Torn = 0;
			// Its island in this step's list, and with `test.cloth-islands`
			// armed, how long its solve took.
			size_t Island = 0;
			uint64_t SolveNanoseconds = 0;
			// Its group's place in the step's `ClothRun::Active`.
			size_t Active = 0;
			// The parts Finish placed, each by its shove times its mass, for
			// the energy meter's count of what placing them lifted.
			Vector3 Placed;
		};

		void Solve(PendingStep &pending, float dt) {
			ParticleSystem &system = pending.State->System;
			ParticleSystem::SubstepHook damp;
			if (!pending.Dampers.empty())
				damp = [&](float h, float, float) { DampSprings(system, pending.Dampers, h); };
			pending.Torn = system.Step(dt, pending.Solve, pending.Colliders, damp);
		}

		// `Solve` and then the group's pictures. The solve is timed while
		// `test.cloth-islands` is armed, to say which island the step's time
		// goes to.
		void SolveWatched(PendingStep &pending, float dt) {
			const auto draw = [&] {
				// A tear changes the triangles, which only `Publish` does.
				if (pending.Torn == 0)
					WorkPictures(*pending.State, pending.Pictures, pending.ShowParticles, pending.Thickness);
			};
			if (!detail::IslandHook.Armed()) [[likely]] {
				Solve(pending, dt);
				draw();
				return;
			}
			const auto start = std::chrono::steady_clock::now();
			Solve(pending, dt);
			pending.SolveNanoseconds = uint64_t(
				std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start)
					.count()
			);
			draw();
		}

		// A part a group left to the soft body step may push, as a sphere round it.
		struct PushablePart {
			ecs::Entity Part;
			Vector3 Position;
			float Radius = 0.0f;
		};

		// Gives a solved group's results to the scene: the parts it pushed are
		// pushed back, and with `present` its lattices are drawn. Each frame
		// list of `later` (the groups after it, gathered before it finished)
		// remembers those parts where they are now, and `left` each pushable
		// part's speed as it leaves them.
		void Finish(
			ecs::Store &store,
			PendingStep &pending,
			std::span<std::map<uint64_t, CFrame> *const> later,
			std::map<uint64_t, Vector3> &left,
			bool present
		) {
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
					pending.Placed = pending.Placed + state.System.ColliderShoves[c] * collider.Mass;
					CFrame moved = placed->Frame;
					shift(moved);
					(void)scene::BulkMoveTo(store, std::span(&part, 1), std::span(&moved, 1));
					for (std::map<uint64_t, CFrame> *frames : later)
						if (const auto seen = frames->find(part.Id); seen != frames->end())
							seen->second = store.Get<scene::Transform>(part)->Frame;
				}
				if (const auto last = state.LastFrames.find(part.Id); last != state.LastFrames.end())
					shift(last->second);
			}
			for (size_t c = 0; c < pending.Parts.size() && c < colliders.size(); ++c)
				if (colliders[c].Mass > 0.0f)
					left[pending.Parts[c].Id] = physics::LinearVelocity(store, pending.Parts[c]);
			// A part gone out of reach has left.
			state.Ways.clear();
			for (size_t c = 0; c < pending.Parts.size() && c < colliders.size(); ++c)
				if (colliders[c].Bounce >= 0.0f && c < state.System.Approaches.size())
					state.Ways[pending.Parts[c].Id] = {
						state.System.Approaches[c], state.System.Leavings[c] != 0
					};
			if (present)
				Publish(
					store,
					state,
					pending.ShowParticles,
					pending.Thickness,
					pending.ShowStress,
					pending.Pictures
				);
			pending.Pictures.clear();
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

		// Whether an inertia block does anything: one as it is made changes
		// nothing.
		bool InertiaActs(const scene::DeformInertia &inertia) {
			return inertia.WorldInertia < 1.0f || inertia.WorldSpeedLimit > 0.0f ||
				   inertia.WorldRotationLimit > 0.0f || inertia.ParticleSpeedLimit > 0.0f ||
				   inertia.TeleportDistance > 0.0f || inertia.TeleportRotation > 0.0f;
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
			// The stress tint reads this tick's particles; the device writes positions only.
			if (row.ShowStress) return false;
			// The device never tears a link, so TearLattice is never asked of it.
			if (state.Torn > 0 || settings.TearStretch > 0.0f) return false;
			// The device solves XPBD by colour, with no particle against particle.
			if (settings.Solver != SolverKind::XPBD || settings.SelfCollision) return false;
			// What it pushes decides the tick, which a frames-late answer cannot.
			if (row.PushParts) return false;
			// The device keeps links off shapes, but has no face test.
			if (settings.EdgeCollision && PassesBetween(state, colliders, settings.Thickness)) return false;
			// The device has no inertia block.
			if (const auto *inertia = store.Get<scene::DeformInertia>(group);
				inertia != nullptr && InertiaActs(*inertia))
				return false;
			// The device has no dashpot on links (a Spring lattice's Bounciness).
			if (!state.System.LinkDampings.empty()) return false;
			// The device has no elastic cap (a Spring lattice's MaxStretch).
			if (!state.System.LinkCaps.empty()) return false;
			// The device draws every particle's sphere; a dropped one shows none.
			if (!state.System.Dropped.empty()) return false;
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
					return !slot.MeshBuilt || slot.DrewParticles != particles || slot.DrewStress ||
						   slot.DrawnUVs != LatticeUVLayout::Rest;
				}))
				Publish(store, state, particles, settings.Thickness, false);
			const float radius = particles ? std::max(settings.Thickness, 1e-3f) : 0.0f;
			for (const LatticeSlot &slot : state.Lattices) {
				if (!store.Alive(slot.Entity)) continue;
				PlaceDrawable(
					store,
					slot,
					ExtentOf(
						std::span(state.System.Positions)
							.subspan(slot.Grid.First, size_t(slot.Grid.Columns) * slot.Grid.Rows)
					),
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

		// The Bounciness a group steps by: its own when set, else the lowest
		// its lattices' fabrics give, else unset (below 0).
		float BouncinessOf(const ecs::Store &store, const GroupState &state, const scene::ClothGroup &row) {
			if (row.Bounciness >= 0.0f) return row.Bounciness;
			float bounciness = -1.0f;
			for (const LatticeSlot &slot : state.Lattices) {
				if (!store.Has<scene::ClothLatticeTuning>(slot.Entity)) continue;
				const float fabric = MaterialOf(store, slot.Entity).Bounciness;
				if (fabric >= 0.0f) bounciness = bounciness < 0.0f ? fabric : std::min(bounciness, fabric);
			}
			return bounciness;
		}
	}

	namespace {
		// What a group is made of, each sorted by entity.
		struct GroupRows {
			std::vector<ecs::Entity> Lattices, Seams, Anchors;
		};

		GroupRows RowsOf(ecs::Store &store, ecs::Entity group) {
			GroupRows rows;
			store.EachDescendant(group, [&](ecs::Entity e) {
				if (store.Get<scene::ClothLattice>(e)) rows.Lattices.push_back(e);
				if (store.Get<scene::ClothSeam>(e)) rows.Seams.push_back(e);
				if (store.Get<scene::ClothAnchor>(e)) rows.Anchors.push_back(e);
			});
			for (std::vector<ecs::Entity> *list : {&rows.Lattices, &rows.Seams, &rows.Anchors})
				std::sort(list->begin(), list->end(), [](ecs::Entity a, ecs::Entity b) {
					return a.Id < b.Id;
				});
			return rows;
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
				const auto [lattices, seams, anchors] = RowsOf(store, group);
				if (SignatureOf(store, group, lattices, seams, anchors) == state.Signature)
					state.Signature = SignatureOf(store, group, lattices, seams, anchors, delta);
				state.System.Translate(delta);
				++state.Edits;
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
		// Substeps for a group that carries what it pushes, under XPBD
		// (cloth-remake.md S19): enough that its fastest carried part under
		// four Stretch links across goes at most a fifth of the shortest link
		// along its path a substep, at most 64 a 1/60 s and never fewer than
		// `substeps`. Three iterations of a stiff sheet against a brick of its
		// own mass do not converge: the links drag a stretched cell into the
		// brick, and a cut a substep leaves stays, so a cell stretched to 3.5
		// times its rest slides over it. A wider part needs wider stretch. More
		// substeps for a ball on an elastic sheet make energy, and for the
		// sheet's own fast particles too (Tried and rejected).
		int CarriedSubsteps(
			const ParticleSystem &system, std::span<const Collider> colliders, int substeps, float dt
		) {
			float cell = INFINITY;
			for (const Link &link : system.Links)
				if (link.Kind == LinkKind::Stretch) cell = std::min(cell, link.Rest);
			if (!(cell > 0.0f) || cell == INFINITY) return substeps;
			float fastest = 0.0f;
			for (const Collider &collider : colliders) {
				if (!collider.Carried || !collider.From) continue;
				const float half = collider.Shape == ColliderShape::Box
									   ? std::min({collider.Size.X, collider.Size.Y, collider.Size.Z})
									   : collider.Size.X;
				if (half < cell * 2.0f)
					fastest =
						std::max(fastest, (collider.Frame.Position - collider.From->Position).Magnitude());
			}
			const float most = cell * 0.2f;
			if (!(fastest > most * float(substeps))) return substeps;
			const int cap = 64 * std::max(1, int(std::lround(dt * 60.0f)));
			return std::max(substeps, std::min(int(std::ceil(fastest / most)), cap));
		}

		// A group stepped this tick, in ascending entity id.
		struct ActiveGroup {
			ecs::Entity Group;
			scene::ClothGroup Row;
			GroupState *State = nullptr;
			GroupRows Rows;
			// Its DeformColliderGroup's name, which ties it and picks its
			// deform colliders.
			core::Name ColliderGroup;
			// Built this step: one that waits for others in its island is
			// built again once they finish, as its anchors are measured off
			// their targets.
			bool Built = false;
			// Its gather before the islands, which it takes when readied. A
			// group that waits is gathered again where the others left its
			// parts.
			std::vector<Collider> Colliders;
			std::vector<ecs::Entity> Parts;
			std::map<uint64_t, CFrame> Seen;
			// Readied: its own frame list is the one its gather filled.
			bool Readied = false;
		};

		// What one cloth step carries to its end, which may come in the soft
		// body step (`ClothHandoff.hpp`).
		struct ClothRun {
			std::vector<PendingStep> Pending;
			std::vector<PushablePart> Pushed;
			size_t Finished = 0;
			std::map<uint64_t, scene::DeviceClothPart> DeviceParts;
			size_t Sent = 0, Solvable = 0;
			// Colliders the groups met, summed.
			size_t Gathered = 0;
			// Times groups found their pieces since the last step's counts.
			size_t PieceFinds = 0;
			// The groups stepped and the islands made of them, whose lists
			// go back to the world at the end.
			std::vector<ActiveGroup> Active;
			detail::Islands Islands;
			// `WorldState::LeftSpeeds` of this step's finishes so far.
			std::map<uint64_t, Vector3> Left;
#if ENGINE_TEST_HOOKS
			// With `test.cloth-energy` armed as the step began, one meter an
			// island, and its time on this thread.
			std::vector<detail::IslandMeter> Meters;
			uint64_t MeterNanoseconds = 0;
#endif
		};

		// Finishes the run's next pending group. Every group after it by
		// entity id remembers the parts it moved where they are now: in its
		// own frames once readied, else in what its gather saw, as if it had
		// been gathered after this finish. One readied earlier keeps them
		// where it met them.
		void FinishNext(ecs::Store &store, ClothRun &run, bool present) {
			PendingStep &step = run.Pending[run.Finished++];
			std::vector<std::map<uint64_t, CFrame> *> later;
			for (size_t k = step.Active + 1; k < run.Active.size(); ++k) {
				ActiveGroup &after = run.Active[k];
				later.push_back(after.Readied ? &after.State->LastFrames : &after.Seen);
			}
			Finish(store, step, later, run.Left, present);
		}

#if ENGINE_TEST_HOOKS
		// Where every group's particles are and were a substep before, then
		// each body an island holds: where it is and how fast it goes. Equal
		// for two runs only if every step gave the same answer to the bit.
		uint64_t
		StateHash(const ecs::Store &store, const WorldState &world, std::span<const ecs::Entity> bodies) {
			uint64_t hash = 1469598103934665603ull;
			auto mix = [&](const Vector3 &v) {
				for (const float f : {v.X, v.Y, v.Z})
					hash = Mix(hash, &f, sizeof(f));
			};
			for (const auto &[id, state] : world.Groups) {
				hash = Mix(hash, &id, sizeof(id));
				for (const Vector3 &p : state.System.Positions)
					mix(p);
				for (const Vector3 &p : state.System.Previous)
					mix(p);
			}
			for (const ecs::Entity body : bodies) {
				hash = Mix(hash, &body.Id, sizeof(body.Id));
				if (const auto *placed = store.Get<scene::Transform>(body)) {
					const CFrame &f = placed->Frame;
					mix(f.Position);
					mix(Vector3(f.QuaternionX, f.QuaternionY, f.QuaternionZ));
					hash = Mix(hash, &f.QuaternionW, sizeof(f.QuaternionW));
				}
				mix(physics::LinearVelocity(store, body));
				mix(physics::AngularVelocity(store, body));
			}
			return hash;
		}

		// Keeps the step's islands and state hash for `ClothIslandsOf`, and
		// logs them every `IslandHook.Value()` ticks.
		void RecordIslands(const ecs::Store &store, WorldState &world, const ClothRun &run) {
			ClothIslandRecord record;
			record.Tick = store.Time().Tick;
			std::vector<uint64_t> solved(run.Islands.Count(), 0);
			for (const PendingStep &step : run.Pending)
				solved[step.Island] += step.SolveNanoseconds;
			std::vector<ecs::Entity> bodies;
			for (size_t i = 0; i < run.Islands.Count(); ++i) {
				ClothIsland &island = record.Islands.emplace_back();
				for (const size_t group : run.Islands.GroupsOf(i))
					island.Groups.push_back(run.Active[group].Group);
				for (const uint64_t body : run.Islands.BodiesOf(i))
					island.Bodies.push_back(ecs::Entity{body});
				bodies.insert(bodies.end(), island.Bodies.begin(), island.Bodies.end());
				for (const size_t group : run.Islands.GroupsOf(i)) {
					island.Particles += run.Active[group].State->System.Count();
					island.Pieces += run.Active[group].State->System.PieceCount;
				}
				island.SolveNanoseconds = solved[i];
			}
			std::sort(bodies.begin(), bodies.end(), [](ecs::Entity a, ecs::Entity b) { return a.Id < b.Id; });
			record.Hash = StateHash(store, world, bodies);
			record.PieceHash = 1469598103934665603ull;
			for (const auto &[id, state] : world.Groups) {
				const std::vector<uint32_t> &pieces = state.System.Pieces;
				record.PieceHash = Mix(record.PieceHash, &id, sizeof(id));
				record.PieceHash = Mix(record.PieceHash, pieces.data(), pieces.size() * sizeof(uint32_t));
			}
			record.PieceFinds = run.PieceFinds;
			const int64_t every = detail::IslandHook.Value();
			if (every > 0 && record.Tick % uint64_t(every) == 0) {
				size_t largest = 0, pieces = 0;
				uint64_t total = 0, busiest = 0;
				for (size_t i = 0; i < record.Islands.size(); ++i) {
					pieces += record.Islands[i].Pieces;
					total += record.Islands[i].SolveNanoseconds;
					busiest = std::max(busiest, record.Islands[i].SolveNanoseconds);
					if (record.Islands[i].Particles > record.Islands[largest].Particles) largest = i;
				}
				const auto share = [&](uint64_t part) {
					return total > 0 ? 100.0 * double(part) / double(total) : 0.0;
				};
				const ClothIsland *big = record.Islands.empty() ? nullptr : &record.Islands[largest];
				ENGINE_INFO(
					"cloth islands at tick {}: {} islands, the largest {} particles in {} groups with {} "
					"bodies and {:.1f}% of {:.3f} ms solving, the busiest {:.1f}%; state hash {:016x}; "
					"{} pieces, found {} times, piece hash {:016x}",
					record.Tick,
					record.Islands.size(),
					big ? big->Particles : 0,
					big ? big->Groups.size() : 0,
					big ? big->Bodies.size() : 0,
					share(big ? big->SolveNanoseconds : 0),
					double(total) / 1e6,
					share(busiest),
					record.Hash,
					pieces,
					record.PieceFinds,
					record.PieceHash
				);
			}
			world.Record = std::move(record);
		}

		// One meter an island, with its bodies as they are before any of its
		// groups readies. Islands share no body, so another island's finish
		// before this one's first ready leaves them as they are now.
		void StartMeters(const ecs::Store &store, ClothRun &run) {
			ENGINE_PROFILE_CAT("cloth energy", core::ProfileCategory::Cloth);
			const auto began = std::chrono::steady_clock::now();
			run.Meters.assign(run.Islands.Count(), {});
			for (size_t i = 0; i < run.Islands.Count(); ++i) {
				detail::IslandMeter &meter = run.Meters[i];
				const std::span<const size_t> groups = run.Islands.GroupsOf(i);
				for (const size_t group : groups)
					meter.Island.Groups.push_back(run.Active[group].Group);
				for (const uint64_t id : run.Islands.BodiesOf(i)) {
					const ecs::Entity part{id};
					// The collider a gather made of it says whether cloth turns it.
					const Collider *gathered = nullptr;
					for (const size_t group : groups) {
						const ActiveGroup &entry = run.Active[group];
						for (size_t c = 0; c < entry.Parts.size() && gathered == nullptr; ++c)
							if (entry.Parts[c] == part) gathered = &entry.Colliders[c];
					}
					meter.Bodies.push_back(detail::MeterBody(store, part, gathered));
					meter.Island.Bodies.push_back(part);
				}
				detail::AddBodies(store, meter.Bodies, meter.Island, meter.Island.Start);
			}
			run.MeterNanoseconds += detail::Elapsed(began);
		}

		// Sums each island's groups and reads its bodies after its last
		// finish, keeps the record for `ClothEnergyOf`, logs it every
		// `EnergyHook.Value()` ticks with the meter's time.
		void RecordEnergy(const ecs::Store &store, WorldState &world, ClothRun &run) {
			ENGINE_PROFILE_CAT("cloth energy", core::ProfileCategory::Cloth);
			const auto began = std::chrono::steady_clock::now();
			uint64_t solving = 0;
			std::vector<Vector3> placed(run.Meters.size());
			for (const PendingStep &step : run.Pending) {
				detail::IslandMeter &meter = run.Meters[step.Island];
				detail::StepEnergy *energy = step.State->Energy.get();
				if (energy == nullptr) {
					detail::Mark(meter.Island, ClothEnergyInput::Unmetered);
					continue;
				}
				detail::AddGroup(*energy, meter.Island);
				solving += energy->Nanoseconds;
				energy->Nanoseconds = 0;
				placed[step.Island] = placed[step.Island] + step.Placed;
			}
			// Round a planet no one vector gives a height, so none is claimed.
			const scene::Gravity *gravity =
				scene::WorldGravityOf(store).Round() ? nullptr : store.Resource<scene::Gravity>();
			ClothEnergyRecord record;
			record.Tick = store.Time().Tick;
			for (size_t i = 0; i < run.Meters.size(); ++i) {
				detail::IslandMeter &meter = run.Meters[i];
				detail::AddBodies(store, meter.Bodies, meter.Island, meter.Island.End);
				// Placing a body where the solver left it gives it no speed, but
				// lifts it.
				if (gravity != nullptr) meter.Island.Place = -double(gravity->Acceleration.Dot(placed[i]));
				detail::Mark(meter.Island, ClothEnergyTerm::Particles);
				record.Islands.push_back(std::move(meter.Island));
			}
			record.MeterNanoseconds = solving + run.MeterNanoseconds + detail::Elapsed(began);
			const int64_t every = detail::EnergyHook.Value();
			if (every > 0 && record.Tick % uint64_t(every) == 0) detail::LogEnergy(record);
			world.EnergyRecord = std::move(record);
		}
#endif

		// The step's end: the device's groups handed on, and its counts.
		void EndCloth(ecs::Store &store, WorldState &world, ClothRun &run) {
			world.Solvable = run.Solvable;
			world.LeftSpeeds = std::move(run.Left);
			scene::SetDeviceCloth(store, std::move(run.DeviceParts));
			size_t particles = 0, links = 0, pieces = 0, sleeping = 0;
			for (const PendingStep &step : run.Pending) {
				particles += step.State->System.Count();
				links += step.State->System.Links.size();
				pieces += step.State->System.PieceCount;
				if (!step.State->System.Asleep.empty()) sleeping += step.State->System.SleepingCount();
			}
			// A group not stepped (disabled, or built empty) keeps its finds
			// for the step it next takes part in.
			for (const PendingStep &step : run.Pending) {
				run.PieceFinds += step.State->System.PieceFinds;
				step.State->System.PieceFinds = 0;
			}
			if (particles != 0)
				ENGINE_DELTA_ROWS("deform.cloth.particles.solve", particles, particles - sleeping);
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
			core::FrameGraph::Count(
				"cloth colliders gathered", core::ProfileCategory::Cloth, static_cast<double>(run.Gathered)
			);
			core::FrameGraph::Count(
				"cloth pieces", core::ProfileCategory::Cloth, static_cast<double>(pieces)
			);
			core::FrameGraph::Count(
				"cloth piece finds", core::ProfileCategory::Cloth, static_cast<double>(run.PieceFinds)
			);
			core::FrameGraph::Count(
				"cloth sleeping particles", core::ProfileCategory::Cloth, static_cast<double>(sleeping)
			);
			size_t largest = 0;
			for (size_t i = 0; i < run.Islands.Count(); ++i) {
				size_t held = 0;
				for (const size_t k : run.Islands.GroupsOf(i))
					held += run.Active[k].State->System.Count();
				largest = std::max(largest, held);
			}
			core::FrameGraph::Count(
				"cloth islands", core::ProfileCategory::Cloth, static_cast<double>(run.Islands.Count())
			);
			core::FrameGraph::Count(
				"cloth largest island", core::ProfileCategory::Cloth, static_cast<double>(largest)
			);
#if ENGINE_TEST_HOOKS
			if (detail::IslandHook.Armed()) RecordIslands(store, world, run);
			if (!run.Meters.empty()) RecordEnergy(store, world, run);
#endif
			world.Islands = std::move(run.Islands);
		}

		detail::PartReach ReachOf(const scene::ClothGroup &row) {
			detail::PartReach reach;
			reach.Margin = PART_REACH + row.Thickness;
			reach.Push = row.PushParts;
			reach.Turns = true;
			reach.Friction = row.Friction;
			// A part within SHOVE_REACH more ties the group to it, so a push
			// by another cloth that carries it into reach is met this step.
			reach.Ties = SHOVE_REACH;
			return reach;
		}

		// A group's pieces for its gather, so each gathers round itself and a
		// dropped particle nowhere; none for a group of one piece and no
		// dropped particle, which keeps the one box it always had.
		std::span<const uint32_t> GatherPieces(const ParticleSystem &system) {
			if (system.PieceCount < 2 && system.Dropped.empty()) return {};
			return system.Pieces;
		}

		// Whether the physics moves `part`: dynamic and simulated, not anchored.
		bool Moves(const ecs::Store &store, ecs::Entity part) {
			const auto *body = store.Get<scene::RigidBody>(part);
			return body != nullptr && body->Kind == scene::BodyKind::Dynamic &&
				   store.Has<scene::Simulated>(part);
		}

		// Whether every particle the group holds hard is held where nothing
		// moves it: by an anchor with no target or on a part the physics
		// does not move. Only then do its held particles push the parts it
		// carries (`Collider::MeetsHeld`), since an anchor riding a part
		// would push that part with the cloth it holds.
		bool HeldStill(const ecs::Store &store, const GroupState &state) {
			for (const AnchorSlot &anchor : state.Anchors) {
				if (anchor.Strength < 1.0f || anchor.Target == ecs::NULL_ENTITY) continue;
				if (store.Get<scene::RigidBody>(anchor.Target) == nullptr || Moves(store, anchor.Target))
					return false;
			}
			return true;
		}

		// Ties a group to what `followed` (an anchor's target, a deform
		// collider's parent) takes its frame from: the nearest part at or
		// above it, when the physics moves it, and the group drawing the
		// lattice or the tracked mesh it follows. A part's own frame is the
		// last link, so the walk stops there.
		void TieTo(
			const ecs::Store &store,
			ecs::Entity followed,
			const std::function<const std::map<uint64_t, size_t> &()> &drawnBy,
			detail::IslandTies &ties
		) {
			if (followed == ecs::NULL_ENTITY) return;
			// Most targets are parts, which are never lattices or tracked points.
			if (const auto *body = store.Get<scene::RigidBody>(followed)) {
				if (body->Kind == scene::BodyKind::Dynamic && store.Has<scene::Simulated>(followed))
					ties.Bodies.push_back(followed.Id);
				return;
			}
			ecs::Entity drawn = followed;
			if (store.Get<scene::TrackedVertex>(followed) != nullptr ||
				store.Get<scene::TrackedTriangle>(followed) != nullptr)
				if (const auto *tracker = store.Get<scene::MeshTracker>(store.ParentOf(followed))) {
					drawn = tracker->Mesh;
					if (Moves(store, drawn)) ties.Bodies.push_back(drawn.Id);
				}
			if (store.Get<scene::ClothLattice>(drawn) != nullptr)
				if (const auto found = drawnBy().find(drawn.Id); found != drawnBy().end())
					ties.Follows.push_back(found->second);
			for (ecs::Entity e = store.ParentOf(followed); e != ecs::NULL_ENTITY; e = store.ParentOf(e))
				if (const auto *body = store.Get<scene::RigidBody>(e)) {
					if (body->Kind == scene::BodyKind::Dynamic && store.Has<scene::Simulated>(e))
						ties.Bodies.push_back(e.Id);
					return;
				}
		}

		// Adds each group's anchors and deform colliders to the bodies its
		// gather tied it to, and joins the groups into islands.
		void TieIslands(
			ecs::Store &store,
			std::span<const ActiveGroup> active,
			std::vector<detail::IslandTies> &ties,
			detail::Islands &islands
		) {
			// Which group draws each lattice, made only once something follows one.
			std::optional<std::map<uint64_t, size_t>> lattices;
			const std::function<const std::map<uint64_t, size_t> &()> drawnBy = [&]() -> const auto & {
				if (!lattices) {
					lattices.emplace();
					for (size_t k = 0; k < active.size(); ++k)
						for (const ecs::Entity lattice : active[k].Rows.Lattices)
							lattices->emplace(lattice.Id, k);
				}
				return *lattices;
			};
			bool colliders = false;
			for (size_t k = 0; k < active.size(); ++k) {
				// A target held by each lattice of a group comes up once per lattice.
				ecs::Entity last = ecs::NULL_ENTITY;
				for (const AnchorSlot &anchor : active[k].State->Anchors)
					if (anchor.Target != last) {
						last = anchor.Target;
						TieTo(store, anchor.Target, drawnBy, ties[k]);
					}
				if (active[k].ColliderGroup.IsValid()) {
					ties[k].Colliders = active[k].ColliderGroup.Id();
					colliders = true;
				}
			}
			if (colliders) {
				// What each deform collider rides, by its group's name.
				std::vector<std::pair<uint32_t, ecs::Entity>> riders;
				store.Query<const scene::DeformCollider>().Each([&](ecs::Entity e,
																	const scene::DeformCollider &row) {
					if (row.Enabled && row.Group.IsValid())
						riders.emplace_back(row.Group.Id(), store.ParentOf(e));
				});
				for (size_t k = 0; k < active.size(); ++k)
					for (const auto &[name, parent] : riders)
						if (ties[k].Colliders != 0 && name == ties[k].Colliders)
							TieTo(store, parent, drawnBy, ties[k]);
			}
			detail::BuildIslands(ties, islands);
		}
	}

	// `StepCloth`; with `leave`, its last solve may be left to the soft body
	// step that follows (`ClothHandoff.hpp`).
	static size_t StepClothRun(ecs::Store &store, float dt, bool present, bool leave) {
		// A cloth step left last tick, with no soft body step to take it.
		detail::FinishLeftCloth(store.Identity());
		WorldState &world = *WorldOf(store, true);
		// No cloth, and none at the last step, whose leavings that step cleared. An offer
		// still counts down, or an old one would meet the first cloth to come.
		if (store.CountMatching<scene::ClothGroup>() == 0 && world.Groups.empty() && world.Solvable == 0 &&
			world.LeftSpeeds.empty() && world.Islands.Count() == 0) {
			(void)scene::TakeDeviceClothOffer(store);
			return 0;
		}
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

		// Groups in different islands share no part, collider or drawn cloth
		// (`ClothIslands.hpp`), so they solve side by side. Each wave readies
		// the next group of every island in island order, solves them
		// together and finishes them in that order. A group that waits for
		// others in its island is readied once they finish, as alone.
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
			if (const auto found = world.Groups.find(moved.Group); found != world.Groups.end()) {
				found->second.Device.Accept(found->second.System, std::move(moved));
				++found->second.Edits;
			}
		pending.reserve(groups.size());
		auto flush = [&] {
			const size_t first = finished;
			if (first == pending.size()) return;
			{
				ENGINE_PROFILE_CAT("cloth solve", core::ProfileCategory::Cloth);
				parallel::Jobs::For(
					pending.size() - first,
					1,
					[&](size_t begin, size_t end) {
						for (size_t k = begin; k < end; ++k)
							SolveWatched(pending[first + k], dt);
					},
					2
				);
			}
			ENGINE_PROFILE_CAT("cloth finish", core::ProfileCategory::Cloth);
			while (finished < pending.size())
				FinishNext(store, *run, present);
		};
		std::vector<ActiveGroup> &active = run->Active;
		active.reserve(groups.size());
		for (const ecs::Entity group : groups) {
			const scene::ClothGroup settingsRow = *store.Get<scene::ClothGroup>(group);
			GroupRows rows = RowsOf(store, group);

			GroupState &state = world.Groups[group.Id];
			const uint64_t signature = SignatureOf(store, group, rows.Lattices, rows.Seams, rows.Anchors);
			bool built = false;
			if (signature != state.Signature) {
				ENGINE_PROFILE_CAT("cloth build", core::ProfileCategory::Cloth);
				ENGINE_DELTA("deform.cloth.groups.build");
				Build(store, state, rows.Lattices, rows.Seams, rows.Anchors);
				state.Signature = signature;
				built = true;
			}
			if (!settingsRow.Enabled || state.System.Positions.empty()) {
				// Held still where it is, which only the device knows to the frame.
				if (state.Device.Sheet != nullptr && offered) {
					Settings held;
					held.Thickness = settingsRow.Thickness;
					PresentDevice(store, state, held, settingsRow.ShowParticles, deviceParts);
				} else if (state.Device.Sheet != nullptr) {
					Publish(store, state, false, settingsRow.Thickness, false);
					state.Device = {};
				}
				continue;
			}
			ActiveGroup &entry = active.emplace_back();
			entry.Group = group;
			entry.Row = settingsRow;
			entry.State = &state;
			entry.Rows = std::move(rows);
			if (const auto *colliderGroup = store.Get<scene::DeformColliderGroup>(group))
				entry.ColliderGroup = colliderGroup->Group;
			entry.Built = built;
		}

		ENGINE_DELTA_ROWS("deform.cloth.groups.step", groups.size(), active.size());
		// Each group's parts, before any group moves them, and the moving
		// ones that tie it to others.
		std::vector<detail::IslandTies> ties(active.size());
		for (size_t k = 0; k < active.size(); ++k) {
			ActiveGroup &entry = active[k];
			if (!entry.Row.CollideWithParts) continue;
			ENGINE_PROFILE_CAT("cloth colliders", core::ProfileCategory::Cloth);
			detail::GatherPartColliders(
				store,
				entry.State->System.Positions,
				ReachOf(entry.Row),
				entry.State->LastFrames,
				entry.Seen,
				entry.Colliders,
				entry.Parts,
				dt,
				GatherPieces(entry.State->System),
				&ties[k].Bodies
			);
		}
		{
			ENGINE_PROFILE_CAT("cloth island build", core::ProfileCategory::Cloth);
			run->Islands = std::move(world.Islands);
			TieIslands(store, active, ties, run->Islands);
		}
#if ENGINE_TEST_HOOKS
		if (detail::EnergyHook.Armed()) [[unlikely]]
			StartMeters(store, *run);
#endif

		// One group readied: its anchors, tuning, settings and colliders, then
		// sent to the device or left pending. `waited`: others in its island
		// finished before it this step.
		auto ready = [&](size_t index, size_t island, bool waited, bool follows) {
			ActiveGroup &entry = active[index];
			entry.Readied = true;
			const ecs::Entity group = entry.Group;
			const scene::ClothGroup &settingsRow = entry.Row;
			GroupState &state = *entry.State;
			if (waited && entry.Built) {
				ENGINE_PROFILE_CAT("cloth build", core::ProfileCategory::Cloth);
				Build(store, state, entry.Rows.Lattices, entry.Rows.Seams, entry.Rows.Anchors);
			}
#if ENGINE_TEST_HOOKS
			// Null unless the meter is on for this step.
			ClothEnergyIsland *metered = run->Meters.empty() ? nullptr : &run->Meters[island].Island;
			// Whether something other than its step wrote the group's
			// particles, links or masses since that step ended.
			bool written = entry.Built || state.Edits != state.EditsSeen;
			if (metered != nullptr) {
				if (entry.Built) detail::Mark(*metered, ClothEnergyInput::Rebuilt);
				if (state.Edits != state.EditsSeen) detail::Mark(*metered, ClothEnergyInput::Edited);
				state.EditsSeen = state.Edits;
			}
			const uint64_t tuned = state.Tuned;
#endif

			// A script's write may move or hold a sleeper: every one wakes.
			state.System.SleepAfter = SleepOn().load(std::memory_order_relaxed) ? CLOTH_SLEEP_AFTER : 0.0f;
			if (state.Edits != state.SleepEdits) {
				state.SleepEdits = state.Edits;
				state.System.Wake();
			}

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
#if ENGINE_TEST_HOOKS
			written = written || state.Tuned != tuned;
			if (metered != nullptr && state.Tuned != tuned) detail::Mark(*metered, ClothEnergyInput::Retuned);
#endif

			auto anyLattice = [&](scene::ClothStretchMode mode) {
				return std::any_of(
					state.Lattices.begin(), state.Lattices.end(), [&](const LatticeSlot &slot) {
						return slot.Mode == mode;
					}
				);
			};
			const bool fixedLattice = anyLattice(scene::ClothStretchMode::Fixed),
					   springLattice = anyLattice(scene::ClothStretchMode::Spring);
			// Unset (below 0, or NaN written from C++), Bounciness changes
			// nothing. Set, it replaces Damping where a Fixed lattice is, by
			// the table for the step's rate (S10, S15), and under VBD puts a
			// dashpot on each Spring lattice's links (cloth-remake.md S14),
			// the row's Damping then as typed.
			const float bounciness = BouncinessOf(store, state, settingsRow);
			const bool bouncy = bounciness >= 0.0f;
			Settings settings;
			settings.Gravity = state.System.Positions.empty() ? settingsRow.Gravity
															  : scene::TurnedGravity(
																	store,
																	scene::WorldGravityOf(store),
																	group,
																	state.System.Positions.front(),
																	settingsRow.Gravity
																);
			settings.Wind = settingsRow.Wind;
			settings.WindDrag = settingsRow.WindDrag;
			settings.Damping = bouncy && fixedLattice
								   ? detail::BouncinessDamping(bounciness, settingsRow.Solver, dt)
								   : settingsRow.Damping;
			// Under XPBD a Spring lattice takes no dashpot (`Bounciness.hpp`);
			// its contact loss is set with the carried parts below.
			const bool springDamped =
				bouncy && springLattice && settingsRow.Solver == scene::ClothSolver::VBD;
			DampSpringLinks(state, springDamped ? detail::BouncinessDampingRatio(bounciness) : 0.0f);
			settings.Thickness = settingsRow.Thickness;
			settings.Friction = settingsRow.Friction;
			// VBD's step damps an elastic sheet by its length (U20), so a set
			// Bounciness on one of only Spring lattices takes half as many
			// substeps again, for Bounciness 1 to come back at 0.7 (D12).
			const bool finer =
				bouncy && springLattice && !fixedLattice && settingsRow.Solver == scene::ClothSolver::VBD;
			settings.Substeps =
				SubstepsForStep(finer ? (settingsRow.Substeps * 3 + 1) / 2 : settingsRow.Substeps, dt);
			settings.Iterations = std::max<int>(1, settingsRow.Iterations);
			settings.SelfCollision = settingsRow.SelfCollision;
			settings.Solver = detail::SolverOf(settingsRow.Solver);
			settings.EdgeCollision = settingsRow.CollisionMode == scene::ClothCollisionMode::Edge;
			const float tear = TearStretchOf(store, state);
			settings.TearStretch = tear;
			settings.TearLattice = true;
			// A sheet that pushes parts back has to stop them, however its
			// solver is getting on: nothing but the limit holds a fast brick.
			// Cloth that tears must get past it, and Spring cloth is its springs.
			if (settingsRow.PushParts && tear == 0.0f)
				for (const LatticeSlot &slot : state.Lattices) {
					if (!store.Has<scene::ClothLattice>(slot.Entity) ||
						slot.Mode == scene::ClothStretchMode::Spring) {
						settings.StretchLimit = 0.0f;
						break;
					}
					settings.StretchLimit = std::max(
						settings.StretchLimit, StretchLimit(MaterialOf(store, slot.Entity).Elasticity)
					);
				}

			std::vector<Collider> colliders;
			std::vector<ecs::Entity> colliderParts;
			if (settingsRow.CollideWithParts) {
				if (waited) {
					ENGINE_PROFILE_CAT("cloth colliders", core::ProfileCategory::Cloth);
					detail::CollectPartColliders(
						store,
						state.System.Positions,
						ReachOf(settingsRow),
						state.LastFrames,
						colliders,
						colliderParts,
						dt,
						GatherPieces(state.System)
					);
				} else {
					state.LastFrames = std::move(entry.Seen);
					colliders = std::move(entry.Colliders);
					colliderParts = std::move(entry.Parts);
				}
				run->Gathered += colliders.size();
			}
			// A group whose lattices are all Spring carries what it pushes
			// through its substeps, so its springs give back what a ball puts
			// in (cloth-remake.md D11); a Fixed lattice is a stopping net, its
			// coupling as it was. A carried part is told what the scene gave
			// it since a cloth last finished with it, this step or the last.
			const bool springs =
				!state.Lattices.empty() &&
				std::all_of(state.Lattices.begin(), state.Lattices.end(), [](const LatticeSlot &slot) {
					return slot.Mode == scene::ClothStretchMode::Spring;
				});
			const bool heldStill = springs && HeldStill(store, state);
			for (size_t c = 0; c < colliderParts.size() && c < colliders.size() && springs; ++c) {
				if (colliders[c].Mass <= 0.0f) continue;
				colliders[c].Carried = true;
				colliders[c].MeetsHeld = heldStill;
				const uint64_t id = colliderParts[c].Id;
				// Its contact loss under XPBD: Bounciness set is the share of
				// its way in the sheet gives back (P15). Under VBD the loss
				// threw cups off the Spring tablecloth, in the substeps or on
				// the speed told alone (cloth-remake.md S19), so VBD keeps its
				// dashpot's floor.
				if (bouncy && settings.Solver == SolverKind::XPBD) {
					colliders[c].Bounce = std::clamp(bounciness, 0.0f, 1.0f);
					if (const auto way = state.Ways.find(id); way != state.Ways.end()) {
						colliders[c].Approach = way->second.first;
						colliders[c].Leaving = way->second.second;
					}
				}
				auto found = run->Left.find(id);
				if (found == run->Left.end() && (found = world.LeftSpeeds.find(id)) == world.LeftSpeeds.end())
					continue;
				colliders[c].Gained = physics::LinearVelocity(store, colliderParts[c]) - found->second;
			}
			const bool carrying =
				std::any_of(colliders.begin(), colliders.end(), [](const Collider &c) { return c.Carried; });
			// Whether the particles' last moves were scaled to a new substep.
			[[maybe_unused]] bool rescaled = false;
			if (carrying && settings.Solver == SolverKind::XPBD) {
				settings.Substeps = CarriedSubsteps(state.System, colliders, settings.Substeps, dt);
				// The solver reads a particle's speed as its last substep's
				// move, so a new substep length keeps the speed.
				const float h = dt / float(settings.Substeps);
				if (state.Substep > 0.0f && h != state.Substep) {
					const float scale = h / state.Substep;
					ParticleSystem &system = state.System;
					for (size_t i = 0; i < system.Positions.size() && i < system.Previous.size(); ++i)
						system.Previous[i] =
							system.Positions[i] - (system.Positions[i] - system.Previous[i]) * scale;
					rescaled = true;
				}
			}
			detail::AppendDeformColliders(
				store, group, entry.ColliderGroup, state.LastColliderFrames, colliders
			);
			// The inertia block, against the first held anchor's target: what
			// the cloth hangs from.
			if (const scene::DeformInertia *inertia = store.Get<scene::DeformInertia>(group)) {
				std::optional<CFrame> reference;
				for (const AnchorSlot &anchor : state.Anchors)
					if (anchor.Target != ecs::NULL_ENTITY && anchor.Strength >= 1.0f)
						if ((reference = TargetFrame(store, anchor.Target))) break;
				if (reference) {
#if ENGINE_TEST_HOOKS
					if (metered != nullptr && InertiaActs(*inertia)) {
						detail::Mark(*metered, ClothEnergyInput::Inertia);
						written = true;
					}
#endif
					// It moves every particle, sleepers too.
					if (InertiaActs(*inertia)) state.System.Wake();
					const detail::InertiaOutcome outcome = detail::ApplyInertia(
						state.System, *inertia, state.Reference, *reference, dt, {}, settings
					);
					// A reset teleport rebuilds the group at its targets.
					if (outcome == detail::InertiaOutcome::Reset) {
						state.Signature = 0;
#if ENGINE_TEST_HOOKS
						if (metered != nullptr) detail::Mark(*metered, ClothEnergyInput::Unmetered);
#endif
						return;
					}
				} else {
					state.Reference.reset();
				}
			}
			state.Substep = dt / float(settings.Substeps);
			std::vector<SpringDamper> dampers = SpringDampers(store, state);
			// A group that follows drawn cloth needs this step's drawing.
			const bool may =
				offered && !follows && DeviceMaySolve(store, group, state, settingsRow, settings, colliders);
			if (may) solvable += state.System.Count();
			if (may && world.UsesDevice &&
				state.Device.Send(group.Id, state.System, settings, state.Tuned, dampers, colliders, dt)) {
				PresentDevice(store, state, settings, settingsRow.ShowParticles, deviceParts);
				++sent;
#if ENGINE_TEST_HOOKS
				if (metered != nullptr) detail::Mark(*metered, ClothEnergyInput::Unmetered);
#endif
				return;
			}
			state.Device = {};
#if ENGINE_TEST_HOOKS
			if (metered != nullptr && !state.Energy) state.Energy = std::make_unique<detail::StepEnergy>();
			if (metered != nullptr && written) state.Energy->Fresh = true;
			// Scaled to this step's substep, the particles keep their speeds:
			// the meter reads the start afresh at it and judges the step
			// (cloth-remake.md S22), where a new substep alone is unjudged.
			if (metered != nullptr && rescaled) {
				state.Energy->Fresh = true;
				state.Energy->LastSubstep = dt / float(settings.Substeps);
				++metered->Rescaled;
			}
			if (metered == nullptr) state.Energy.reset();
			state.System.Energy = state.Energy.get();
#endif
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
			step.ShowStress = settingsRow.ShowStress;
			step.Thickness = settingsRow.Thickness;
			if (present && !step.ShowStress) step.Pictures = BeginPictures(store, state);
			step.Island = island;
			step.Active = index;
		};
		// Each island's last group goes in the last wave, so the most is
		// left to solve beside the soft bodies.
		size_t waves = 0;
		for (size_t i = 0; i < run->Islands.Count(); ++i)
			waves = std::max(waves, run->Islands.GroupsOf(i).size());
		for (size_t wave = 0; wave < waves; ++wave) {
			// What the soft body step must know of is the last wave's pushes.
			pushed.clear();
			for (size_t i = 0; i < run->Islands.Count(); ++i) {
				const std::span<const size_t> island = run->Islands.GroupsOf(i);
				const size_t start = waves - island.size();
				if (wave >= start) ready(island[wave - start], i, wave > start, run->Islands.Follows[i]);
			}
			if (wave + 1 < waves) flush();
		}
		const size_t stepped = pending.size() + sent;
		if (leave && finished < pending.size()) {
			// Solved beside the soft bodies, and finished before any of them.
			detail::ClothHandoff handoff;
			handoff.Groups = pending.size() - finished;
			handoff.Solve = [run, first = finished, dt](size_t k) {
				SolveWatched(run->Pending[first + k], dt);
			};
			handoff.Finish = [run, store = &store, world = &world, present] {
				ENGINE_PROFILE_CAT("cloth finish", core::ProfileCategory::Cloth);
				while (run->Finished < run->Pending.size())
					FinishNext(*store, *run, present);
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
		const size_t count = size_t(slot->Grid.Columns) * slot->Grid.Rows;
		const auto &pieces = group->System.Pieces;
		return LatticeParticles{
			std::span(positions.data() + slot->Grid.First, count),
			slot->Grid.Columns,
			slot->Grid.Rows,
			pieces.empty() ? std::span<const uint32_t>() : std::span(pieces.data() + slot->Grid.First, count),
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
		bool IsDropped(const ParticleSystem &system, uint32_t particle) {
			return !system.Dropped.empty() && system.Dropped[particle];
		}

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
		++group->Edits;
		return true;
	}

	bool
	Place(ecs::Store &store, ecs::Entity lattice, uint32_t column, uint32_t row, const Vector3 &position) {
		uint32_t index = 0;
		GroupState *group = Particle(store, lattice, column, row, index);
		if (group == nullptr || IsDropped(group->System, index)) return false;
		group->System.Positions[index] = group->System.Previous[index] = position;
		++group->Edits;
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
		if (group == nullptr || IsDropped(group->System, index)) return false;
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
		++group->Edits;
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
		const size_t torn = TornLinks(store, lattice);
		const uint32_t first = slot->Grid.First;
		const uint32_t end = first + slot->Grid.Columns * slot->Grid.Rows;
		if (group->System.Mend(first, end, TearStretchOf(store, *group)) == 0) return 0;
		slot->TornSeen = SIZE_MAX;
		++group->Edits;
		// The scraps it joined to a held piece are tethered as they were
		// before they tore (cloth-pieces.md U5).
		Retether(store, *group);
		return torn - TornLinks(store, lattice);
	}

	namespace {
		// The group of a ClothGroup entity, or null before it has stepped.
		GroupState *GroupOf(const ecs::Store &store, ecs::Entity group) {
			WorldState *world = WorldOf(store, false);
			if (world == nullptr || store.Get<scene::ClothGroup>(group) == nullptr) return nullptr;
			const auto found = world->Groups.find(group.Id);
			if (found == world->Groups.end()) return nullptr;
			found->second.Asked = true;
			return &found->second;
		}

		// One byte a particle, set where an anchor of any strength or a zero
		// inverse mass (a script's Pin) holds it; a dropped particle is not
		// held.
		std::vector<uint8_t> HeldParticles(const ParticleSystem &system) {
			std::vector<uint8_t> held(system.Count(), 0);
			for (const Anchor &anchor : system.Anchors)
				if (anchor.Particle < held.size() && anchor.Strength > 0.0f) held[anchor.Particle] = 1;
			for (size_t p = 0; p < held.size(); ++p)
				if (system.InverseMasses[p] == 0.0f && !IsDropped(system, uint32_t(p))) held[p] = 1;
			return held;
		}
	}

	std::vector<ClothPiece> PiecesOf(const ecs::Store &store, ecs::Entity group) {
		GroupState *found = GroupOf(store, group);
		if (found == nullptr) return {};
		GroupState &state = *found;
		const ParticleSystem &system = state.System;
		const std::vector<uint32_t> &labels = system.Pieces;
		if (labels.size() != system.Positions.size()) return {};
		const std::vector<uint8_t> held = HeldParticles(system);
		const std::vector<float> stretch = ParticleStretches(store, state);
		// A piece's id is its lowest particle, so walking up meets it first
		// and the list comes out by ascending Id.
		std::vector<ClothPiece> pieces;
		pieces.reserve(system.PieceCount);
		std::vector<uint32_t> slotOf(labels.size(), UINT32_MAX);
		for (uint32_t p = 0; p < uint32_t(labels.size()); ++p) {
			const uint32_t id = labels[p];
			if (id == NO_PIECE) continue;
			if (slotOf[id] == UINT32_MAX) {
				slotOf[id] = uint32_t(pieces.size());
				pieces.push_back(ClothPiece{id});
			}
			ClothPiece &piece = pieces[slotOf[id]];
			piece.Held = piece.Held || held[p] != 0;
			++piece.Particles;
			piece.Stretch = std::max(piece.Stretch, stretch[p]);
		}
		return pieces;
	}

	bool DropPiece(ecs::Store &store, ecs::Entity group, uint32_t id) {
		GroupState *found = GroupOf(store, group);
		if (found == nullptr) return false;
		ParticleSystem &system = found->System;
		const std::vector<uint32_t> &labels = system.Pieces;
		if (labels.size() != system.Positions.size() || id >= labels.size() || labels[id] != id) return false;
		const std::vector<uint8_t> held = HeldParticles(system);
		std::vector<uint32_t> particles;
		for (uint32_t p = id; p < uint32_t(labels.size()); ++p) {
			if (labels[p] != id) continue;
			if (held[p]) return false;
			particles.push_back(p);
		}
		(void)system.Drop(particles);
		// Its links tore without a step, so `Torn` did not move: each lattice
		// counts its drawn triangles again.
		for (LatticeSlot &slot : found->Lattices)
			slot.TornSeen = SIZE_MAX;
		return true;
	}

	std::vector<float> StretchOf(const ecs::Store &store, ecs::Entity lattice) {
		GroupState *group = nullptr;
		const LatticeSlot *slot = MutableSlot(store, lattice, group);
		if (slot == nullptr) return {};
		const std::vector<float> most = ParticleStretches(store, *group);
		const auto first = most.begin() + slot->Grid.First;
		return std::vector<float>(first, first + size_t(slot->Grid.Columns) * slot->Grid.Rows);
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

#if ENGINE_TEST_HOOKS
	void SetClothSleep(bool on) {
		SleepOn().store(on, std::memory_order_relaxed);
	}

	size_t SleepingOf(const ecs::Store &store, ecs::Entity entity) {
		if (const GroupState *found = GroupOf(store, entity)) return found->System.SleepingCount();
		const WorldState *world = WorldOf(store, false);
		const GroupState *group = nullptr;
		const LatticeSlot *slot = world != nullptr ? FindSlot(*world, entity, group) : nullptr;
		if (slot == nullptr || group->System.Asleep.empty()) return 0;
		const auto asleep = group->System.Asleep.begin() + slot->Grid.First;
		return size_t(std::count(asleep, asleep + slot->Grid.Columns * slot->Grid.Rows, uint8_t(1)));
	}

	void WatchClothIslands(int logEvery) {
		detail::IslandHook.Arm(std::max(logEvery, 0));
	}

	void UnwatchClothIslands() {
		detail::IslandHook.Disarm();
	}

	std::optional<ClothIslandRecord> ClothIslandsOf(const ecs::Store &store) {
		const WorldState *world = WorldOf(store, false);
		if (world == nullptr || !detail::IslandHook.Armed()) return std::nullopt;
		return world->Record;
	}

	void WatchClothEnergy(int logEvery) {
		detail::EnergyHook.Arm(std::max(logEvery, 0));
	}

	void UnwatchClothEnergy() {
		detail::EnergyHook.Disarm();
	}

	std::optional<ClothEnergyRecord> ClothEnergyOf(const ecs::Store &store) {
		const WorldState *world = WorldOf(store, false);
		if (world == nullptr || !detail::EnergyHook.Armed()) return std::nullopt;
		return world->EnergyRecord;
	}

	size_t TethersOf(const ecs::Store &store, ecs::Entity lattice) {
		const WorldState *world = WorldOf(store, false);
		if (world == nullptr) return 0;
		const GroupState *group = nullptr;
		return FindSlot(*world, lattice, group) == nullptr ? 0 : group->System.Tethers.size();
	}
#endif
}
