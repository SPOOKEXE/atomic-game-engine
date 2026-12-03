// Portal panes: pushing eyes out of panes, opening portals, the portal body
// view and portal crossings.

#include "cameras/SurfaceCamerasInternal.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/CameraContinuation.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/cameras/ViewEye.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/environment/Sunlight.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <span>
#include <vector>

namespace engine::scene {

	namespace {
		using core::CFrame;
		using core::Vector3;
		using ecs::Entity;
		using ecs::NULL_ENTITY;
		using ecs::Store;
		using surface_camera_detail::CrossingOf;
		using surface_camera_detail::GatherSeams;
		using surface_camera_detail::LinkedPortalOf;
		using surface_camera_detail::NearestCrossing;
		using surface_camera_detail::Seams;

		// Controller clearance keeps the eye off the oblique plane. Script cameras
		// may approach closer; PortalNearPlane adapts to their actual distance.
		constexpr float SEAM_TOUCH = 2.0f * PORTAL_NEAR_MIN;
	}

	bool ClearOfPanes(ecs::Store &store, Vector3 &at) {
		std::vector<PortalSeam> &seams = Seams();
		GatherSeams(store, seams);

		for (const PortalSeam &seam : seams) {
			// Both local captures and cross-world images use mapped perspective
			// cameras. Only the oblique plane's small clearance is needed here.
			constexpr float clearance = SEAM_TOUCH;

			const float offset = SeamOffset(seam, at);
			if (std::abs(offset) >= clearance) {
				continue;
			}

			// **Inside the rectangle and not merely the plane**, which is
			// `CrossingOf`'s distinction: a plane is infinite and a pane is not,
			// and an eye level with a doorway but well to the side of it is
			// standing in a wall rather than in a hole.
			const Vector3 along = at - seam.Centre;
			const float first = along.Dot(seam.First) / seam.First.Dot(seam.First);
			const float second = along.Dot(seam.Second) / seam.Second.Dot(seam.Second);
			if (std::abs(first) > 1.0f || std::abs(second) > 1.0f) {
				continue;
			}

			// **The side it is nearer, and zero counts as behind** - the same
			// tie-break `SeamMapping` makes, so a viewpoint pushed out of a pane
			// and a body carried through one never disagree about which room
			// they are in.
			const float side = offset > 0.0f ? 1.0f : -1.0f;
			at = at + seam.Normal * (side * clearance - offset);
			return true;
		}

		return false;
	}

	size_t OpenPortals(ecs::Store &store) {
		// **Gathered before anything is written**, so one pane shared by several
		// portal cameras receives one decision and no deferred component writes.
		// A pane is open when any valid, enabled mouth on it is open. A disabled
		// mouth closes a pane that has no other live mouth, keeping collision in
		// step with rendering and crossing.
		struct Opening {
			ecs::Entity Pane;
			bool Open = false;
		};
		static thread_local std::vector<Opening> openings;
		openings.clear();

		store.Each<const Portal, const SurfaceCamera>(
			[&](ecs::Entity camera, const Portal &, const SurfaceCamera &) {
				// **The pane is the camera's parent**, which is the same
				// resolution `CrossPortals` and `AimSurfaceCameras` make - a
				// `SurfaceCamera` is a `PVInstance` with a placement and no size,
				// so it is not the thing anybody can walk into.
				const ecs::Entity pane = store.ParentOf(camera);
				if (pane == NULL_ENTITY) {
					return;
				}

				openings.push_back(Opening{pane, LinkedPortalOf(store, camera) != nullptr});
			}
		);

		std::sort(openings.begin(), openings.end(), [](const Opening &left, const Opening &right) {
			return left.Pane.Id < right.Pane.Id;
		});

		size_t opened = 0;
		std::vector<PortalSeam> seams;
		GatherSeams(store, seams);
		for (size_t first = 0; first < openings.size();) {
			size_t after = first + 1;
			bool open = openings[first].Open;
			while (after < openings.size() && openings[after].Pane == openings[first].Pane) {
				open = open || openings[after].Open;
				after++;
			}

			const ecs::Entity pane = openings[first].Pane;
			const Collider *collider = store.Get<Collider>(pane);
			if (collider == nullptr) {
				first = after;
				continue;
			}
			const Collider authored = *collider;
			const auto *rim = store.Get<PortalRim>(pane);
			if (!open && rim != nullptr) {
				for (const ecs::Entity part : rim->Parts)
					if (store.Alive(part)) store.Destroy(part);
				store.Remove<PortalRim>(pane);
			}
			if (open && !collider->Trigger && rim == nullptr) {
				const auto seam = std::find_if(seams.begin(), seams.end(), [&](const auto &candidate) {
					return candidate.Pane == pane;
				});
				if (seam != seams.end()) {
					const float apertureFirst = seam->First.Magnitude();
					const float apertureSecond = seam->Second.Magnitude();
					const float thickness = seam->RimThickness;
					if (thickness > 0) {
						const float outerFirst = apertureFirst + thickness;
						const float outerSecond = apertureSecond + thickness;
						const auto frame =
							core::CFrame::LookAt(seam->Centre, seam->Centre + seam->Normal, seam->Up);
						PortalRim created;
						const std::array<core::Vector3, 4> centres{
							core::Vector3{-outerFirst + thickness * .5f, 0, 0},
							core::Vector3{outerFirst - thickness * .5f, 0, 0},
							core::Vector3{0, -outerSecond + thickness * .5f, 0},
							core::Vector3{0, outerSecond - thickness * .5f, 0},
						};
						const std::array<core::Vector3, 4> extents{
							core::Vector3{thickness * .5f, outerSecond, collider->Extent.Z},
							core::Vector3{thickness * .5f, outerSecond, collider->Extent.Z},
							core::Vector3{apertureFirst, thickness * .5f, collider->Extent.Z},
							core::Vector3{apertureFirst, thickness * .5f, collider->Extent.Z},
						};
						for (size_t index = 0; index < created.Parts.size(); ++index) {
							created.Parts[index] = store.Create();
							store.Set(
								created.Parts[index], scene::Transform{frame * core::CFrame(centres[index])}
							);
							scene::Collider edge = authored;
							edge.Extent = extents[index];
							edge.Trigger = false;
							store.Set(created.Parts[index], edge);
						}
						store.Set(pane, created);
					}
				}
			}
			if (collider->Trigger == open) {
				first = after;
				continue;
			}

			// **`Set` rather than a write through the reference, because this
			// is a change the broad phase has to see.** `SyncBroadphase` reads
			// the row's stamp to decide whether static geometry moved, and a
			// collider that became a trigger without one would keep being solved
			// against until something else happened to touch the row. It stamps
			// only when the authored activation changes, not once per tick.
			Collider opened_ = authored;
			opened_.Trigger = open;
			store.Set(pane, opened_);
			opened += open ? 1u : 0u;
			first = after;
		}

		return opened;
	}

	bool PortalCrossing(ecs::Store &store, const Vector3 &from, const Vector3 &to, PortalHop &hop) {
		// **Gathered once per world state, not once per ray.** A character casts
		// several portal rays a tick and every one used to walk every portal and
		// recompute its faces. The seams are a function of the portals, the
		// cameras, the placements and sizes of their panes, and the hierarchy,
		// so the list is reused while none of those has moved. A component whose
		// mutable pointer has escaped cannot vouch for itself and is gathered
		// fresh every time, which is the old behaviour.
		struct SeamCache {
			uint64_t Identity = 0;
			uint64_t Layout = 0;
			std::array<uint64_t, 4> Versions{};
			bool Valid = false;
			std::vector<PortalSeam> Seams;
		};
		static thread_local SeamCache cache;
		const std::array<ecs::ComponentId, 4> inputs{
			ecs::Components::Of<Portal>(),
			ecs::Components::Of<SurfaceCamera>(),
			ecs::Components::Of<Transform>(),
			ecs::Components::Of<Bounds>(),
		};
		std::array<uint64_t, 4> versions{};
		bool trusted = true;
		for (size_t at = 0; at < inputs.size(); at++) {
			trusted = trusted && !store.ComponentMutationEscaped(inputs[at]);
			versions[at] = store.ComponentMutationVersion(inputs[at]);
		}
		const bool fresh = trusted && cache.Valid && cache.Identity == store.Identity() &&
						   cache.Layout == store.LayoutRevision() && cache.Versions == versions;
		if (!fresh) {
			// A crossing returns entities and geometry, never the presentation paths.
			GatherSeams(store, cache.Seams, false);
			cache.Identity = store.Identity();
			cache.Layout = store.LayoutRevision();
			cache.Versions = versions;
			cache.Valid = trusted;
		}
		return NearestCrossing(cache.Seams, from, to, hop) != nullptr;
	}

	bool PortalCrossing(ecs::Store &store, const Vector3 &from, const Vector3 &to, SeamTransform &through) {
		PortalHop hop;
		if (!PortalCrossing(store, from, to, hop)) {
			return false;
		}
		through = hop.Through;
		return true;
	}
}
