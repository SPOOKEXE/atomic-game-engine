// See `engine/deform/ClothSystem.hpp`.

#include "DeformColliders.hpp"
#include "Inertia.hpp"
#include "ParticleView.hpp"

#include <engine/deform/ClothSystem.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/scene/characters/Skinning.hpp>
#include <engine/scene/deform/BoneControllers.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/deform/DeformCollider.hpp>
#include <engine/scene/deform/MeshTracker.hpp>
#include <engine/scene/editable/EditableMesh.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>

namespace engine::deform {

	namespace {
		// How far from the cloth a part's frame is remembered: as far as a
		// collider may move in a step and still be swept (Settings::SweepLimit).
		constexpr float SWEEP_REACH = 20.0f;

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
		};

		struct AnchorSlot {
			ecs::Entity Target;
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
		};

		struct WorldState {
			std::map<uint64_t, GroupState> Groups;
		};

		// Worlds by `Store::Identity`. A step only touches its own world's
		// entry, and the lock covers the map, not the solve.
		std::mutex &WorldsLock() {
			static std::mutex lock;
			return lock;
		}

		std::map<uint64_t, WorldState> &Worlds() {
			static std::map<uint64_t, WorldState> worlds;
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

		uint64_t SignatureOf(
			const ecs::Store &store,
			ecs::Entity group,
			const std::vector<ecs::Entity> &lattices,
			const std::vector<ecs::Entity> &seams,
			const std::vector<ecs::Entity> &anchors
		) {
			uint64_t hash = 1469598103934665603ull;
			hash = Mix(hash, &group.Id, sizeof(group.Id));
			for (const ecs::Entity e : lattices) {
				hash = Mix(hash, &e.Id, sizeof(e.Id));
				// TearStretch is read each step, so changing it keeps the cloth.
				scene::ClothLattice row = *store.Get<scene::ClothLattice>(e);
				row.TearStretch = 0.0f;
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
				slot.Drawn = slot.Grid.Triangles;
				// Its faces, for shapes smaller than a cell.
				for (size_t t = 0; t + 2 < slot.Grid.Triangles.size(); t += 3)
					state.System.Faces.push_back(
						{slot.Grid.Triangles[t], slot.Grid.Triangles[t + 1], slot.Grid.Triangles[t + 2]}
					);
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

			// Tethers to what is pinned (not merely pulled), loose by the most
			// elastic lattice's stretch so they never hold cloth tighter than its
			// links would. Along the links when lattices are sewn, since sewn
			// rest shapes are not one flat sheet.
			std::vector<uint32_t> held;
			for (const AnchorSlot &anchor : state.Anchors)
				if (anchor.Strength >= 1.0f)
					held.insert(held.end(), anchor.Particles.begin(), anchor.Particles.end());
			std::sort(held.begin(), held.end());
			held.erase(std::unique(held.begin(), held.end()), held.end());
			float slack = 0.0f;
			for (const ecs::Entity e : lattices)
				slack = std::max(slack, TetherSlack(store.Get<scene::ClothLattice>(e)->Elasticity));
			state.System.Tether(held, slack, !seams.empty());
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
			std::vector<ecs::Entity> &bodies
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
					if (wasNear && !detail::SameFrame(last->second, transform.Frame))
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
					if (push)
						if (const scene::RigidBody *body = store.Get<scene::RigidBody>(entity);
							body != nullptr && body->Kind == scene::BodyKind::Dynamic)
							shape.Mass = std::max(body->Mass, 1e-6f);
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

				// Drop triangles that lost an edge to a tear. Particle spheres
				// move every vertex, so drawing them rebuilds the mesh.
				bool indicesChanged = !slot.MeshBuilt || particles || slot.DrewParticles != particles;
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
				if (indicesChanged) {
					scene::EditableMeshGeometry geometry;
					geometry.Positions = doubled;
					for (int side = 0; side < 2; ++side)
						for (uint32_t r = 0; r < grid.Rows; ++r)
							for (uint32_t c = 0; c < grid.Columns; ++c)
								geometry.UVs.emplace_back(
									float(c) / float(grid.Columns - 1), 1.0f - float(r) / float(grid.Rows - 1)
								);
					geometry.Normals.assign(doubled.size(), Vector3(0, 0, 1));
					// White and opaque: the lattice's Color and Transparency tint it.
					geometry.Colours.assign(doubled.size(), core::Color3(1, 1, 1));
					geometry.Alphas.assign(doubled.size(), 1.0f);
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
					(void)scene::SetEditableVertexStream(
						store,
						slot.Entity,
						scene::EditableVertexStream::Position,
						std::as_bytes(std::span(doubled.data(), doubled.size()))
					);
				}
				(void)scene::RecalculateEditableMeshNormals(store, slot.Entity);

				// The drawable sits at the particles' centre with the particles'
				// own extent, so the renderer's fit-to-bounds is the identity.
				Vector3 low = positions[0], high = low;
				for (uint32_t i = 0; i < count; ++i) {
					const Vector3 &p = positions[i];
					low = Vector3(std::min(low.X, p.X), std::min(low.Y, p.Y), std::min(low.Z, p.Z));
					high = Vector3(std::max(high.X, p.X), std::max(high.Y, p.Y), std::max(high.Z, p.Z));
				}
				if (particles) {
					low = low - Vector3(thickness, thickness, thickness);
					high = high + Vector3(thickness, thickness, thickness);
				}
				const Vector3 half = (high - low) * 0.5f;
				if (auto *transform = store.GetMutable<scene::Transform>(slot.Entity)) {
					if (auto *previous = store.GetMutable<scene::PreviousTransform>(slot.Entity))
						previous->Frame = transform->Frame;
					transform->Frame = CFrame((low + high) * 0.5f);
				}
				if (auto *bounds = store.GetMutable<scene::Bounds>(slot.Entity))
					bounds->HalfExtent =
						Vector3(std::max(half.X, 1e-3f), std::max(half.Y, 1e-3f), std::max(half.Z, 1e-3f));
				if (auto *visual = store.GetMutable<scene::Visual>(slot.Entity)) {
					const core::Name name = scene::EditableMeshContentName(store, slot.Entity);
					if (visual->Mesh != name) visual->Mesh = name;
				}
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

	size_t StepCloth(ecs::Store &store, float dt, bool present) {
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

		size_t stepped = 0;
		std::vector<Collider> colliders;
		for (const ecs::Entity group : groups) {
			const scene::ClothGroup settingsRow = *store.Get<scene::ClothGroup>(group);
			std::vector<ecs::Entity> lattices, seams, anchors;
			store.EachDescendant(group, [&](ecs::Entity e) {
				if (store.Get<scene::ClothLattice>(e)) lattices.push_back(e);
				if (store.Get<scene::ClothSeam>(e)) seams.push_back(e);
				if (store.Get<scene::ClothAnchor>(e)) anchors.push_back(e);
			});
			auto byId = [](ecs::Entity a, ecs::Entity b) { return a.Id < b.Id; };
			std::sort(lattices.begin(), lattices.end(), byId);
			std::sort(seams.begin(), seams.end(), byId);
			std::sort(anchors.begin(), anchors.end(), byId);

			GroupState &state = world.Groups[group.Id];
			const uint64_t signature = SignatureOf(store, group, lattices, seams, anchors);
			if (signature != state.Signature) {
				Build(store, state, lattices, seams, anchors);
				state.Signature = signature;
			}
			if (!settingsRow.Enabled || state.System.Positions.empty()) continue;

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
			settings.EdgeCollision = settingsRow.CollisionMode == scene::ClothCollisionMode::Edge;
			float tear = 0.0f;
			for (const LatticeSlot &slot : state.Lattices)
				if (const auto *row = store.Get<scene::ClothLattice>(slot.Entity);
					row && row->TearStretch > 1.0f)
					tear = tear == 0.0f ? row->TearStretch : std::min(tear, row->TearStretch);
			settings.TearStretch = tear;

			std::vector<ecs::Entity> colliderParts;
			if (settingsRow.CollideWithParts)
				Collect(
					store,
					state,
					2.0f + settingsRow.Thickness,
					settingsRow.PushParts,
					settingsRow.Friction,
					colliders,
					colliderParts
				);
			else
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
			state.Torn += state.System.Step(dt, settings, colliders);
			// What the cloth was pushed by, it pushes back.
			for (size_t c = 0; c < colliderParts.size() && c < state.System.ColliderImpulses.size(); ++c)
				if (colliders[c].Mass > 0.0f && state.System.ColliderImpulses[c].MagnitudeSquared() > 0.0f)
					(void)physics::ApplyImpulse(
						store, colliderParts[c], state.System.ColliderImpulses[c] * -1.0f
					);
			++stepped;
			if (present) Publish(store, state, settingsRow.ShowParticles, settingsRow.Thickness);
		}
		return stepped;
	}

	void RegisterClothSystem(ecs::Scheduler &scheduler, bool present) {
		if (scheduler.HasSystem("deform.cloth", ecs::Phase::Simulation)) return;
		// After physics has moved its bodies and scripts have moved theirs, so
		// cloth is swept against where parts went this tick, not last tick.
		scheduler.Add(
			"deform.cloth",
			ecs::Phase::Simulation,
			[present](ecs::Store &store) { (void)StepCloth(store, store.Time().Delta, present); },
			ecs::SystemOrder{{}, {}, {}, {"physics.simulation", "script-heartbeat"}}
		);
	}

	std::optional<LatticeParticles> ParticlesOf(const ecs::Store &store, ecs::Entity lattice) {
		const WorldState *world = WorldOf(store, false);
		if (world == nullptr) return std::nullopt;
		const GroupState *group = nullptr;
		const LatticeSlot *slot = FindSlot(*world, lattice, group);
		if (slot == nullptr) return std::nullopt;
		const auto &positions = group->System.Positions;
		return LatticeParticles{
			std::span(positions.data() + slot->Grid.First, size_t(slot->Grid.Columns) * slot->Grid.Rows),
			slot->Grid.Columns,
			slot->Grid.Rows,
		};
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
			return const_cast<LatticeSlot *>(slot);
		}

		bool Inside(const deform::Lattice &grid, const Link &link) {
			const uint32_t end = grid.First + grid.Columns * grid.Rows;
			return link.A >= grid.First && link.A < end && link.B >= grid.First && link.B < end;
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
			torn += link.Torn && Inside(slot->Grid, link) ? 1 : 0;
		return torn;
	}

	size_t Mend(ecs::Store &store, ecs::Entity lattice) {
		GroupState *group = nullptr;
		LatticeSlot *slot = MutableSlot(store, lattice, group);
		if (slot == nullptr) return 0;
		size_t mended = 0;
		for (Link &link : group->System.Links) {
			if (!link.Torn || !Inside(slot->Grid, link)) continue;
			link.Torn = false;
			++mended;
		}
		if (mended > 0) slot->TornSeen = SIZE_MAX;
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
		std::lock_guard guard(WorldsLock());
		Worlds().erase(store.Identity());
	}
}
