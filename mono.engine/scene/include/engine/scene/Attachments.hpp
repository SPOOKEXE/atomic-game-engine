#pragma once

// Where an `Attachment` actually is, once a frame.
//
// **One flat pass, and that is the whole point of the design.** `scene`'s
// standing rule is that every transform is world space and nothing propagates
// it - `Components.hpp` opens with it - and an attachment is the one thing that
// has to be relative to something. The resolution is kept to a single loop over
// a single component type rather than becoming a transform hierarchy.
//
// **An attachment under another resolves against the part both sit under.** The
// parts of a `VisualEffect`, itself an attachment, are placed this way. The local
// frames are composed up to the part and no resolved frame is read, so the answer
// does not depend on which rows the pass visits first.
//
// @tier L7 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// Fills every `Attachment::WorldFrame` from its parent part.
	//
	// A `void(Store &)` so it registers as an ordinary system, which is what lets
	// every host that owns a world register the same pass rather than each
	// growing its own.
	//
	// **Every host registers it, and the phase follows from what that host reads
	// the field for.** It is not presentation-only, and treating it as such is
	// what left the two sides of a session disagreeing until v0.19:
	//
	//   - `mono.client`'s scripted and presented worlds run it in `PreSimulation`
	//     - `effects::RefreshEmitters` wants a spawn point before the tick moves
	//     anything - and again in `PreRender`, for what a script reads then.
	//   - `mono.client`'s *replica* runs it in `PreRender` alone. A replica ticks
	//     no simulation, and its attachments stood at the world origin without it.
	//   - `mono.server` runs it in `PostSimulation`, where the tick's transforms
	//     are final. Nothing there draws; what the authority needs is the
	//     *reported* write, which is what makes `WorldCFrame` and `WorldPosition`
	//     fire their change signal for a server script.
	//
	// **What is made for one picture does not read the field.** A ribbon and a
	// lamp hang on the part where it is drawn, so they call `DrawnAttachment`
	// below; `effects::ParticleSystem` places a spawn from the field, and so does
	// whoever wants a light at the tick. A caller that needs a world frame
	// *during* the tick - a weld, a constraint - should call that one rather than
	// move this pass.
	//
	// An attachment whose parent is not a `BasePart`, or has no parent at all,
	// takes its local frame as its world frame. That is the useful state rather
	// than an error: it makes an attachment usable as a bare point in space,
	// which is what a beam between two world positions needs.
	//
	// Skips attachments marked `Unpresented` (in storage, outside Workspace and
	// any ViewportFrame); they keep the world frame they last had.
	//
	// @param store The world to resolve in.
	// @return How many attachments were resolved.
	size_t ResolveAttachments(ecs::Store &store);

	// The world-space frame of one attachment, resolved on the spot.
	//
	// **For the callers that cannot wait for the pass**, which is exactly two: a
	// script reading `attachment.WorldCFrame` on the frame it created one, and a
	// test. Everything on the draw path reads the resolved field, because doing
	// this per reader is the hierarchy walk the field exists to avoid.
	//
	// @param store      The world.
	// @param attachment The attachment instance.
	// @return Its world frame, or its local frame when it has no part parent.
	core::CFrame ResolveAttachment(const ecs::Store &store, ecs::Entity attachment);

	// Where a part carries what hangs on it in this picture: `RenderFrameOf` for a
	// part that is drawn, its row for a hidden one. A hidden part has no sure last
	// tick, because `SyncRendered` seeds one only for a part that appears.
	//
	// @param store The world.
	// @param part  The part.
	// @param frame Written only when this returns true.
	// @return Whether the part has a placement.
	bool DrawnCarrier(const ecs::Store &store, ecs::Entity part, core::CFrame &frame);

	// Where an attachment is drawn in this picture, on its part's `DrawnCarrier`.
	// A beam from a drawn part to a hidden one has one end between the ticks and
	// the other at the tick, each on its own part.
	//
	// **Only for what is built for one picture**, a ribbon or a face image. What
	// steps, and what a script reads, is at the tick.
	//
	// @param store      The world.
	// @param attachment The attachment instance.
	// @return Its drawn frame, or its local frame when it has no part parent.
	core::CFrame DrawnAttachment(const ecs::Store &store, ecs::Entity attachment);

	// Where a part or an attachment carries a child in this picture, as a light is
	// carried: `DrawnAttachment` for an attachment, `DrawnCarrier` for a part.
	//
	// @param store  The world.
	// @param parent The part or attachment.
	// @param frame  Written only when this returns true.
	// @return Whether the parent has a placement.
	bool DrawnParent(const ecs::Store &store, ecs::Entity parent, core::CFrame &frame);

	// The part an attachment is placed by, past any attachments between them.
	//
	// @param store      The world.
	// @param attachment The attachment instance.
	// @param local      Receives its frame relative to that part, or its frame in
	//                   the world when there is no part.
	// @return The nearest ancestor with a `Transform`, or a null entity when
	//         something that is neither a part nor an attachment comes first.
	ecs::Entity AttachmentPart(const ecs::Store &store, ecs::Entity attachment, core::CFrame &local);

	// The `Attachment` class id, registering the scene tree on first call.
	//
	// **Derives from `Instance` rather than from `PVInstance`**, which is the
	// same omission `Sound` makes and for a related reason: a `PVInstance` has a
	// `Transform`, and a `Transform` on an attachment would be a second opinion
	// about where it is beside the `CFrame` it already carries relative to its
	// parent. Roblox's `Attachment` derives from `Instance` too.
	//
	// @return The class id.
	ecs::ClassId AttachmentClass();
}
