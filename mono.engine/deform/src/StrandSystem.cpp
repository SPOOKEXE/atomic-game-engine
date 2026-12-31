// See `engine/deform/StrandSystem.hpp`.

#include "DeformColliders.hpp"
#include "Inertia.hpp"
#include "OriginShift.hpp"
#include "PartColliders.hpp"
#include "ParticleGeometry.hpp"
#include "ParticleView.hpp"
#include "WorldLease.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/deform/Lattice.hpp>
#include <engine/deform/ParticleSystem.hpp>
#include <engine/deform/Presentation.hpp>
#include <engine/deform/StrandSystem.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/deform/BoneControllers.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/deform/DeformCollider.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/scene/streaming/WorldOrigin.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <optional>

namespace engine::deform {

	namespace {
		// Each 1/60 s, 480 substeps a second: a thread's segments are short.
		constexpr int STRAND_SUBSTEPS = 8;
		constexpr int STRAND_ITERATIONS = 2;
		// How far past its rest length a segment is left after each substep.
		constexpr float STRAND_STRAIN = 0.01f;
		constexpr float STRAND_FRICTION = 0.3f;
		constexpr float STRAND_RADIANS_PER_DEGREE = 3.14159265358979f / 180.0f;

		// One strand's particles in its parent's system.
		struct StrandSlot {
			ecs::Entity Entity;
			uint32_t First = 0;
			uint32_t Count = 0;
			// Its points in the parent's frame, and each segment's rest length
			// and link.
			std::vector<Vector3> Points;
			std::vector<float> Rest;
			std::vector<uint32_t> Segments;
			// What the last draw built, so a draw that changes no triangle
			// only rewrites positions and normals.
			bool MeshBuilt = false;
			bool DrewParticles = false;
			int32_t DrawnSides = -1;
			size_t TornSeen = SIZE_MAX;
		};

		// The strands under one parent, solved together.
		struct StrandSet {
			uint64_t Signature = 0;
			ParticleSystem System;
			std::vector<StrandSlot> Strands;
			// Per particle, whether it follows the parent.
			std::vector<uint8_t> Held;
			// The parent's frame and the inertia frame at the last step.
			std::optional<CFrame> LastParent;
			std::optional<CFrame> LastReference;
			// Each collider part's and DeformCollider's frame at the last step.
			std::map<uint64_t, CFrame> LastFrames;
			std::map<uint64_t, CFrame> LastColliderFrames;
			size_t Torn = 0;
		};

		struct StrandWorld {
			// By parent entity.
			std::map<uint64_t, StrandSet> Sets;
		};

		std::mutex &StrandWorldsLock() {
			static std::mutex lock;
			return lock;
		}

		// Never destroyed, since a world in a static outlives statics made after
		// it and forgets itself here as it goes.
		std::map<uint64_t, StrandWorld> &StrandWorlds() {
			static auto &worlds = *new std::map<uint64_t, StrandWorld>;
			return worlds;
		}

		StrandWorld *StrandWorldOf(const ecs::Store &store, bool create) {
			std::lock_guard guard(StrandWorldsLock());
			auto &worlds = StrandWorlds();
			const auto found = worlds.find(store.Identity());
			if (found != worlds.end()) return &found->second;
			if (!create) return nullptr;
			return &worlds[store.Identity()];
		}

		void ForgetStrandWorld(uint64_t identity) {
			std::lock_guard guard(StrandWorldsLock());
			StrandWorlds().erase(identity);
		}

		void MoveStrandWorld(uint64_t from, uint64_t to) {
			std::lock_guard guard(StrandWorldsLock());
			detail::Rekey(StrandWorlds(), from, to);
		}

		uint64_t StrandMix(uint64_t hash, const void *data, size_t size) {
			const auto *bytes = static_cast<const unsigned char *>(data);
			for (size_t i = 0; i < size; ++i)
				hash = (hash ^ bytes[i]) * 1099511628211ull;
			return hash;
		}

		Vector3 UnitOr(const Vector3 &v, const Vector3 &otherwise) {
			const float length = v.Magnitude();
			return length > 1e-9f ? v / length : otherwise;
		}

		// What a rebuild depends on: the strands, their points, held counts,
		// masses and bending. The rest is read each step.
		uint64_t StrandSignature(
			const ecs::Store &store, ecs::Entity parent, const std::vector<ecs::Entity> &strands
		) {
			uint64_t hash = 1469598103934665603ull;
			hash = StrandMix(hash, &parent.Id, sizeof(parent.Id));
			for (const ecs::Entity e : strands) {
				const scene::ClothStrand &row = *store.Get<scene::ClothStrand>(e);
				hash = StrandMix(hash, &e.Id, sizeof(e.Id));
				hash = StrandMix(hash, &row.Count, sizeof(row.Count));
				hash = StrandMix(
					hash, row.Points, sizeof(Vector3) * std::min<size_t>(row.Count, scene::STRAND_CAPACITY)
				);
				hash = StrandMix(hash, &row.Held, sizeof(row.Held));
				hash = StrandMix(hash, &row.Mass, sizeof(row.Mass));
				hash = StrandMix(hash, &row.Bending, sizeof(row.Bending));
			}
			return hash;
		}

		void BuildStrands(
			const ecs::Store &store,
			StrandSet &set,
			const std::vector<ecs::Entity> &strands,
			const CFrame &parent
		) {
			set = StrandSet{};
			std::vector<uint32_t> held;
			for (const ecs::Entity e : strands) {
				const scene::ClothStrand &row = *store.Get<scene::ClothStrand>(e);
				StrandSlot slot;
				slot.Entity = e;
				slot.Count = std::min<uint32_t>(row.Count, uint32_t(scene::STRAND_CAPACITY));
				slot.First = uint32_t(set.System.Count());
				slot.Points.assign(row.Points, row.Points + slot.Count);
				const float inverse = float(slot.Count) / std::max(row.Mass, 1e-3f);
				for (const Vector3 &point : slot.Points)
					(void)set.System.AddParticle(parent.PointToWorldSpace(point), inverse);
				for (uint32_t k = 0; k + 1 < slot.Count; ++k) {
					slot.Segments.push_back(uint32_t(set.System.Links.size()));
					set.System.Connect(slot.First + k, slot.First + k + 1, 0.0f, LinkKind::Stretch);
					slot.Rest.push_back(set.System.Links.back().Rest);
				}
				const float bend = BendCompliance(row.Bending);
				for (uint32_t k = 0; k + 2 < slot.Count; ++k)
					set.System.Connect(slot.First + k, slot.First + k + 2, bend, LinkKind::Bend);
				const uint32_t holding = uint32_t(std::clamp<int32_t>(row.Held, 0, int32_t(slot.Count)));
				for (uint32_t k = 0; k < holding; ++k)
					held.push_back(slot.First + k);
				set.Strands.push_back(std::move(slot));
			}
			set.Held.assign(set.System.Count(), 0);
			for (const uint32_t p : held)
				set.Held[p] = 1;
			// Along the strand, as loose as a segment may stretch.
			set.System.Tether(held, STRAND_STRAIN, true);
		}

		// The inertia block's frame: the parent's, or for a strand under a
		// bone the skeleton's root bone.
		std::optional<CFrame> ReferenceOf(const ecs::Store &store, ecs::Entity parent) {
			if (store.Get<scene::Bone>(parent) == nullptr) return scene::TargetFrameOf(store, parent);
			ecs::Entity root = parent;
			for (ecs::Entity up = store.ParentOf(root); up != ecs::NULL_ENTITY && store.Get<scene::Bone>(up);
				 up = store.ParentOf(up))
				root = up;
			return scene::TargetFrameOf(store, root);
		}

		// After each substep: every segment back within STRAND_STRAIN of its
		// rest and within AngleLimit of its rest turn, root to tip, moving the
		// end further from the held points (Muller, "Fast simulation of
		// inextensible hair and fur", 2012); then out of the shapes again.
		void HoldStrands(
			const ecs::Store &store,
			StrandSet &set,
			const CFrame &parent,
			std::span<const Collider> colliders,
			float thickness,
			float to
		) {
			ParticleSystem &system = set.System;
			std::vector<Vector3> &p = system.Positions;
			for (const StrandSlot &slot : set.Strands) {
				const scene::ClothStrand *row = store.Get<scene::ClothStrand>(slot.Entity);
				const float limit = row ? row->AngleLimit * STRAND_RADIANS_PER_DEGREE : 0.0f;
				for (uint32_t k = 0; k + 1 < slot.Count; ++k) {
					const uint32_t a = slot.First + k, b = a + 1;
					if (system.Links[slot.Segments[k]].Torn || set.Held[b]) continue;
					Vector3 d = p[b] - p[a];
					float length = d.Magnitude();
					if (length < 1e-9f) continue;
					const float most = slot.Rest[k] * (1.0f + STRAND_STRAIN);
					if (length > most) {
						p[b] = p[a] + d * (most / length);
						d = p[b] - p[a];
						length = most;
					}
					if (!(limit > 0.0f) || k == 0 || system.Links[slot.Segments[k - 1]].Torn) continue;
					const Vector3 before = UnitOr(p[a] - p[a - 1], d / length);
					const Vector3 restBefore =
						UnitOr(parent.VectorToWorldSpace(slot.Points[k] - slot.Points[k - 1]), before);
					const Vector3 restHere =
						UnitOr(parent.VectorToWorldSpace(slot.Points[k + 1] - slot.Points[k]), d / length);
					const Vector3 expected =
						CFrame::FromRotationBetweenVectors(restBefore, before).VectorToWorldSpace(restHere);
					const Vector3 here = d / length;
					const float cosine = std::clamp(here.Dot(expected), -1.0f, 1.0f);
					if (std::acos(cosine) <= limit) continue;
					const Vector3 side = here - expected * cosine;
					const float sideLength = side.Magnitude();
					if (sideLength < 1e-6f) continue;
					p[b] =
						p[a] + (expected * std::cos(limit) + side * (std::sin(limit) / sideLength)) * length;
				}
			}
			for (const Collider &collider : colliders) {
				const detail::FrameMath frame(
					collider.From ? Between(*collider.From, collider.Frame, to) : collider.Frame
				);
				// Past the shape's furthest point, with room for rounding.
				const float reach = detail::ShapeReach(collider.Shape, collider.Size, thickness);
				const float far = reach * reach * 1.01f;
				for (size_t i = 0; i < p.size(); ++i) {
					if (set.Held[i] || system.InverseMasses[i] == 0.0f) continue;
					if ((p[i] - frame.Position).MagnitudeSquared() > far) continue;
					Vector3 surface, normal;
					float depth = 0.0f;
					detail::ClosestLocal(
						collider.Shape, collider.Size, frame.PointToObjectSpace(p[i]), surface, normal, depth
					);
					if (depth + thickness > 0.0f)
						p[i] = p[i] + frame.VectorToWorldSpace(normal) * (depth + thickness);
				}
			}
		}

		// A strand's tube (or ribbon facing `eye`), with each particle as a
		// sphere when `looks` is not empty. Not `whole`, only the positions and
		// normals, for a mesh that keeps the rest.
		scene::EditableMeshGeometry StrandGeometry(
			std::span<const Vector3> points,
			const std::vector<uint8_t> &torn,
			float radius,
			int32_t sides,
			const std::optional<Vector3> &eye,
			std::span<const detail::ParticleLook> looks,
			bool whole
		) {
			scene::EditableMeshGeometry geometry;
			const size_t n = points.size();
			auto add = [&](const Vector3 &position, const Vector3 &normal, float u, float v) {
				geometry.Positions.push_back(position);
				geometry.Normals.push_back(normal);
				if (!whole) return;
				geometry.UVs.emplace_back(u, v);
				// White and opaque: the strand's Color and Transparency tint it.
				geometry.Colours.emplace_back(1.0f, 1.0f, 1.0f);
				geometry.Alphas.push_back(0.0f);
			};
			std::vector<Vector3> tangents(n);
			for (size_t k = 0; k < n; ++k)
				tangents[k] =
					UnitOr(points[std::min(k + 1, n - 1)] - points[k > 0 ? k - 1 : 0], Vector3(0, -1, 0));
			const float along = n > 1 ? 1.0f / float(n - 1) : 0.0f;

			if (sides == 0) {
				// Two sheets, front and back, of a strip turned to face the eye.
				for (int sheet = 0; sheet < 2; ++sheet) {
					for (size_t k = 0; k < n; ++k) {
						const Vector3 toward = eye ? *eye - points[k] : Vector3(0, 0, 1);
						Vector3 side = UnitOr(tangents[k].Cross(toward), Vector3());
						if (side.MagnitudeSquared() == 0.0f)
							side = UnitOr(tangents[k].Cross(Vector3(0, 1, 0)), Vector3(1, 0, 0));
						const Vector3 facing = side.Cross(tangents[k]) * (sheet == 0 ? 1.0f : -1.0f);
						add(points[k] - side * radius, facing, 0.0f, float(k) * along);
						add(points[k] + side * radius, facing, 1.0f, float(k) * along);
					}
				}
				const uint32_t back = uint32_t(n * 2);
				for (size_t k = 0; whole && k + 1 < n; ++k) {
					if (torn[k]) continue;
					const uint32_t a = uint32_t(k * 2), b = a + 1, c = a + 2, d = a + 3;
					geometry.Indices.insert(geometry.Indices.end(), {a, b, c, b, d, c});
					geometry.Indices.insert(
						geometry.Indices.end(), {back + a, back + c, back + b, back + b, back + c, back + d}
					);
				}
			} else {
				// Rings carried along the strand by parallel transport, so they
				// do not twist where it bends.
				const uint32_t count = uint32_t(sides);
				const Vector3 &first = tangents[0];
				Vector3 normal = std::abs(first.Y) < 0.9f ? Vector3(0, 1, 0) : Vector3(1, 0, 0);
				for (size_t k = 0; k < n; ++k) {
					const Vector3 &t = tangents[k];
					normal = UnitOr(
						normal - t * normal.Dot(t), UnitOr(t.Cross(Vector3(1, 0, 0)), Vector3(0, 0, 1))
					);
					const Vector3 binormal = t.Cross(normal);
					for (uint32_t s = 0; s < count; ++s) {
						const float angle = 6.2831853f * float(s) / float(count);
						const Vector3 out = normal * std::cos(angle) + binormal * std::sin(angle);
						add(points[k] + out * radius, out, float(s) / float(count), float(k) * along);
					}
				}
				for (size_t k = 0; whole && k + 1 < n; ++k) {
					if (torn[k]) continue;
					for (uint32_t s = 0; s < count; ++s) {
						const uint32_t a = uint32_t(k) * count + s, b = uint32_t(k) * count + (s + 1) % count;
						const uint32_t c = a + count, d = b + count;
						geometry.Indices.insert(geometry.Indices.end(), {a, d, c, a, b, d});
					}
				}
				// A fan over each end.
				for (const bool tip : {false, true}) {
					const size_t k = tip ? n - 1 : 0;
					const uint32_t centre = uint32_t(geometry.Positions.size());
					add(points[k], tangents[k] * (tip ? 1.0f : -1.0f), 0.5f, float(k) * along);
					const uint32_t ring = uint32_t(k) * count;
					for (uint32_t s = 0; whole && s < count; ++s) {
						const uint32_t here = ring + s, next = ring + (s + 1) % count;
						if (tip)
							geometry.Indices.insert(geometry.Indices.end(), {centre, here, next});
						else
							geometry.Indices.insert(geometry.Indices.end(), {centre, next, here});
					}
				}
			}
			if (whole && !looks.empty()) detail::AppendParticleSpheres(geometry, points, looks, radius);
			return geometry;
		}

		// Draws each strand of `set`.
		void PublishStrands(ecs::Store &store, StrandSet &set, const std::optional<Vector3> &eye) {
			const ParticleSystem &system = set.System;
			for (StrandSlot &slot : set.Strands) {
				if (!store.Alive(slot.Entity)) continue;
				const scene::ClothStrand *row = store.Get<scene::ClothStrand>(slot.Entity);
				if (row == nullptr || slot.Count < 2) continue;
				const std::span<const Vector3> points(system.Positions.data() + slot.First, slot.Count);
				std::vector<uint8_t> torn(slot.Count - 1, 0);
				size_t tornCount = 0;
				for (uint32_t k = 0; k + 1 < slot.Count; ++k) {
					torn[k] = system.Links[slot.Segments[k]].Torn ? 1 : 0;
					tornCount += torn[k];
				}
				std::vector<detail::ParticleLook> looks;
				if (row->ShowParticles) {
					looks.assign(slot.Count, detail::ParticleLook::Free);
					for (uint32_t k = 0; k < slot.Count; ++k) {
						const uint32_t i = slot.First + k;
						if (set.Held[i])
							looks[k] = detail::ParticleLook::Pinned;
						else if (i < system.Touching.size() && system.Touching[i])
							looks[k] = detail::ParticleLook::Touching;
					}
				}
				const int32_t sides = row->Sides == 0 ? 0 : std::clamp(row->Sides, 3, 8);
				const float radius = std::max(row->Radius, 1e-3f);
				const bool rebuild = !slot.MeshBuilt || slot.DrewParticles != row->ShowParticles ||
									 slot.DrawnSides != sides || slot.TornSeen != tornCount;
				scene::EditableMeshGeometry geometry =
					StrandGeometry(points, torn, radius, sides, eye, looks, rebuild);
				slot.DrewParticles = row->ShowParticles;
				slot.DrawnSides = sides;
				slot.TornSeen = tornCount;
				Vector3 low = geometry.Positions[0], high = low;
				for (const Vector3 &p : geometry.Positions) {
					low = Vector3(std::min(low.X, p.X), std::min(low.Y, p.Y), std::min(low.Z, p.Z));
					high = Vector3(std::max(high.X, p.X), std::max(high.Y, p.Y), std::max(high.Z, p.Z));
				}
				if (row->ShowParticles) detail::GrowBySpheres(low, high, points, looks, radius);
				if (rebuild) {
					(void)scene::ReplaceEditableMesh(store, slot.Entity, std::move(geometry));
					slot.MeshBuilt = true;
				} else {
					// A mesh someone else cut is made again at the next draw.
					if (row->ShowParticles)
						slot.MeshBuilt = detail::MoveParticleSpheres(
							store, slot.Entity, geometry.Positions, points, looks, radius
						);
					else
						(void)scene::SetEditableVertexStream(
							store,
							slot.Entity,
							scene::EditableVertexStream::Position,
							std::as_bytes(std::span(geometry.Positions))
						);
					// The spheres keep the normals they were made with.
					if (slot.MeshBuilt)
						(void)scene::SetEditableVertexStream(
							store,
							slot.Entity,
							scene::EditableVertexStream::Normal,
							std::as_bytes(std::span(geometry.Normals)),
							0,
							uint32_t(geometry.Normals.size())
						);
				}
				// The drawable sits at the points' centre with their own extent,
				// so the renderer's fit-to-bounds is the identity.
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

		// Where the world's camera is, for ribbons to face.
		std::optional<Vector3> EyeOf(const ecs::Store &store) {
			const scene::ActiveCamera *active = store.Resource<scene::ActiveCamera>();
			if (active == nullptr || !store.Alive(active->Entity)) return std::nullopt;
			const scene::Transform *transform = store.Get<scene::Transform>(active->Entity);
			if (transform == nullptr) return std::nullopt;
			return transform->Frame.Position;
		}

		// Steps the strands of one parent.
		void StepSet(
			ecs::Store &store,
			StrandSet &set,
			ecs::Entity parent,
			const std::vector<ecs::Entity> &strands,
			const CFrame &parentFrame,
			float dt
		) {
			ParticleSystem &system = set.System;
			const ecs::Entity lead = strands[0];
			const scene::ClothStrand &row = *store.Get<scene::ClothStrand>(lead);
			const CFrame reference = ReferenceOf(store, parent).value_or(parentFrame);
			const scene::DeformInertia *inertiaRow = store.Get<scene::DeformInertia>(lead);
			const scene::DeformInertia inertia = inertiaRow ? *inertiaRow : scene::DeformInertia{};
			if (!set.LastParent) set.LastParent = parentFrame;
			const std::optional<CFrame> lastReference = set.LastReference;

			// Held points follow the parent from where it was last step.
			system.Anchors.clear();
			std::vector<uint32_t> particles;
			std::vector<Vector3> lastPlaces, places;
			for (const StrandSlot &slot : set.Strands)
				for (uint32_t k = 0; k < slot.Count; ++k) {
					particles.push_back(slot.First + k);
					places.push_back(parentFrame.PointToWorldSpace(slot.Points[k]));
					lastPlaces.push_back(set.LastParent->PointToWorldSpace(slot.Points[k]));
					if (!set.Held[slot.First + k]) continue;
					Anchor anchor;
					anchor.Particle = slot.First + k;
					anchor.Target = places.back();
					if (!(lastPlaces.back() == anchor.Target)) anchor.From = lastPlaces.back();
					system.Anchors.push_back(anchor);
				}

			Settings settings;
			settings.Gravity = scene::TurnedGravity(
				store, scene::WorldGravityOf(store), parent, parentFrame.Position, row.Gravity
			);
			settings.Wind = row.Wind;
			settings.WindDrag = row.WindDrag;
			settings.Damping = row.Damping;
			settings.Substeps = SubstepsForStep(STRAND_SUBSTEPS, dt);
			settings.Iterations = STRAND_ITERATIONS;
			settings.Friction = STRAND_FRICTION;
			settings.EdgeCollision = true;
			float thickness = 0.0f, tear = 0.0f;
			for (const ecs::Entity e : strands) {
				const scene::ClothStrand &strand = *store.Get<scene::ClothStrand>(e);
				thickness = std::max(thickness, strand.Radius);
				if (strand.TearStretch > 1.0f)
					tear = tear == 0.0f ? strand.TearStretch : std::min(tear, strand.TearStretch);
			}
			settings.Thickness = thickness;
			settings.TearStretch = tear;

			// The inertia frame's motion, as cloth takes it; then the parent's
			// motion relative to that frame (a limb under a root bone) by its
			// LocalInertia share.
			const detail::InertiaOutcome outcome =
				detail::ApplyInertia(system, inertia, set.LastReference, reference, dt, lastPlaces, settings);
			if (outcome == detail::InertiaOutcome::Reset) {
				for (size_t k = 0; k < particles.size(); ++k)
					system.Positions[particles[k]] = system.Previous[particles[k]] = places[k];
				for (Anchor &anchor : system.Anchors)
					anchor.From.reset();
			} else if (outcome == detail::InertiaOutcome::Felt && lastReference) {
				detail::ApplyLocalInertia(
					system, inertia.LocalInertia, *lastReference, reference, particles, lastPlaces, places
				);
			}
			const bool jumped = outcome != detail::InertiaOutcome::Felt;

			std::vector<Collider> colliders;
			std::vector<ecs::Entity> colliderParts;
			if (row.CollideWithParts)
				detail::CollectPartColliders(
					store,
					system.Positions,
					{.Margin = 2.0f + thickness,
					 .Skip = parent,
					 .Push = false,
					 .Turns = false,
					 .Friction = std::nullopt,
					 .Ties = 0.0f},
					set.LastFrames,
					colliders,
					colliderParts,
					dt
				);
			else
				set.LastFrames.clear();
			const scene::DeformColliderGroup *group = store.Get<scene::DeformColliderGroup>(lead);
			detail::AppendDeformColliders(
				store, lead, group ? group->Group : core::Name(), set.LastColliderFrames, colliders
			);
			if (jumped)
				for (Collider &collider : colliders)
					collider.From.reset();

			set.Torn += system.Step(dt, settings, colliders, [&](float, float, float to) {
				HoldStrands(store, set, parentFrame, colliders, thickness, to);
			});
			set.LastParent = parentFrame;
		}

		const StrandSlot *FindStrand(const StrandWorld &world, ecs::Entity strand, const StrandSet *&set) {
			for (const auto &[id, candidate] : world.Sets)
				for (const StrandSlot &slot : candidate.Strands)
					if (slot.Entity == strand) {
						set = &candidate;
						return &slot;
					}
			return nullptr;
		}
	}

	namespace {
		// Moves this world's strands with its origin.
		void ShiftStrands(ecs::Store &store, const Vector3 &delta) {
			StrandWorld *world = StrandWorldOf(store, false);
			if (world == nullptr) return;
			for (auto &[parent, set] : world->Sets) {
				if (scene::HasOwnSpace(store, ecs::Entity{parent})) continue;
				set.System.Translate(delta);
				detail::MoveFrame(set.LastParent, delta);
				detail::MoveFrame(set.LastReference, delta);
				detail::MoveFrames(set.LastFrames, delta);
				detail::MoveFrames(set.LastColliderFrames, delta);
			}
		}
	}

	size_t StepStrands(ecs::Store &store, float dt, bool present) {
		StrandWorld &world = *StrandWorldOf(store, true);
		if (world.Sets.empty() && store.CountMatching<scene::ClothStrand>() == 0) return 0;
		std::map<uint64_t, std::pair<ecs::Entity, std::vector<ecs::Entity>>> byParent;
		store.Query<const scene::ClothStrand>().Each([&](ecs::Entity e, const scene::ClothStrand &row) {
			const ecs::Entity parent = store.ParentOf(e);
			if (!row.Enabled || row.Count < 2 || parent == ecs::NULL_ENTITY) return;
			auto &entry = byParent[parent.Id];
			entry.first = parent;
			entry.second.push_back(e);
		});
		for (auto it = world.Sets.begin(); it != world.Sets.end();)
			it = byParent.contains(it->first) ? std::next(it) : world.Sets.erase(it);
		if (!(dt > 0.0f)) return 0;

		const std::optional<Vector3> eye = present ? EyeOf(store) : std::nullopt;
		size_t stepped = 0, strandCount = 0, particles = 0;
		for (auto &[id, entry] : byParent) {
			auto &[parent, strands] = entry;
			std::sort(strands.begin(), strands.end(), [](ecs::Entity a, ecs::Entity b) {
				return a.Id < b.Id;
			});
			const std::optional<CFrame> parentFrame = scene::TargetFrameOf(store, parent);
			if (!parentFrame) continue;
			StrandSet &set = world.Sets[id];
			const uint64_t signature = StrandSignature(store, parent, strands);
			if (signature != set.Signature) {
				ENGINE_PROFILE_CAT("strand build", core::ProfileCategory::Cloth);
				ENGINE_DELTA("deform.strands.build");
				BuildStrands(store, set, strands, *parentFrame);
				set.Signature = signature;
			}
			{
				ENGINE_PROFILE_CAT("strand solve", core::ProfileCategory::Cloth);
				StepSet(store, set, parent, strands, *parentFrame, dt);
			}
			++stepped;
			strandCount += strands.size();
			particles += set.System.Count();
			if (present) {
				ENGINE_PROFILE_CAT("strand publish", core::ProfileCategory::Cloth);
				PublishStrands(store, set, eye);
			}
		}
		ENGINE_DELTA_ROWS("deform.strands.step", byParent.size(), stepped);
		core::FrameGraph::Count("strands", core::ProfileCategory::Cloth, static_cast<double>(strandCount));
		core::FrameGraph::Count(
			"strand particles", core::ProfileCategory::Cloth, static_cast<double>(particles)
		);
		return stepped;
	}

	void RegisterStrandSystem(ecs::Scheduler &scheduler, bool present) {
		if (scheduler.HasSystem("deform.strands", ecs::Phase::Simulation)) return;
		(void)world::RegisterOriginShift("deform.strands", ShiftStrands);
		// After physics and scripts have moved what strands hang from and meet.
		scheduler.Add(
			"deform.strands",
			ecs::Phase::Simulation,
			[present, lease = std::make_shared<detail::WorldLease>(&ForgetStrandWorld, &MoveStrandWorld)](
				ecs::Store &store
			) {
				lease->Note(store.Identity(), store.Time().Tick);
				(void)StepStrands(store, store.Time().Delta, Presents(store, present));
			},
			ecs::SystemOrder{{}, {}, {}, {"physics.simulation", "script-heartbeat"}}
		);
		scheduler.SetCategory("deform.strands", core::ProfileCategory::Cloth);
	}

	std::optional<std::span<const core::Vector3>>
	StrandParticlesOf(const ecs::Store &store, ecs::Entity strand) {
		const StrandWorld *world = StrandWorldOf(store, false);
		if (world == nullptr) return std::nullopt;
		const StrandSet *set = nullptr;
		const StrandSlot *slot = FindStrand(*world, strand, set);
		if (slot == nullptr) return std::nullopt;
		return std::span<const core::Vector3>(set->System.Positions.data() + slot->First, slot->Count);
	}

	size_t TornSegments(const ecs::Store &store, ecs::Entity strand) {
		const StrandWorld *world = StrandWorldOf(store, false);
		if (world == nullptr) return 0;
		const StrandSet *set = nullptr;
		const StrandSlot *slot = FindStrand(*world, strand, set);
		if (slot == nullptr) return 0;
		size_t torn = 0;
		for (const uint32_t link : slot->Segments)
			torn += set->System.Links[link].Torn ? 1 : 0;
		return torn;
	}

	bool ResetStrands(ecs::Store &store, ecs::Entity strand) {
		StrandWorld *world = StrandWorldOf(store, false);
		if (world == nullptr) return false;
		for (auto it = world->Sets.begin(); it != world->Sets.end(); ++it)
			for (const StrandSlot &slot : it->second.Strands)
				if (slot.Entity == strand) {
					world->Sets.erase(it);
					return true;
				}
		return false;
	}

	void ForgetStrands(const ecs::Store &store) {
		ForgetStrandWorld(store.Identity());
	}
}
