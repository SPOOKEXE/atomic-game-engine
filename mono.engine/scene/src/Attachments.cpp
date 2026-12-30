#include <engine/core/DeltaProfile.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/LocalIntent.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <span>
#include <utility>
#include <vector>

namespace engine::scene {

	namespace {
		// How many attachments may hang under one another.
		constexpr int MAX_ATTACHMENT_DEPTH = 16;

		// Whether two frames are the same value.
		//
		// **A free function because `core::CFrame` has no `operator==`**, and
		// giving it one is not this file's call: an equality on a rotation
		// invites `q` and `-q` - the same orientation, opposite quaternions - to
		// compare unequal, and every caller would inherit that surprise. Here
		// the two sides are the same product of the same inputs, so bitwise is
		// exactly the question being asked.
		bool Same(const core::CFrame &left, const core::CFrame &right) {
			return left.Position == right.Position && left.QuaternionX == right.QuaternionX &&
				   left.QuaternionY == right.QuaternionY && left.QuaternionZ == right.QuaternionZ &&
				   left.QuaternionW == right.QuaternionW;
		}
	}

	// A `Transform` is the test rather than a class check, because that is what is
	// needed: `IsA("BasePart")` would refuse a `Model` root that has a place.
	ecs::Entity AttachmentPart(const ecs::Store &store, ecs::Entity attachment, core::CFrame &local) {
		const Attachment *point = store.Get<Attachment>(attachment);
		local = point == nullptr ? core::CFrame{} : point->Frame;
		for (int depth = 0; point != nullptr && depth < MAX_ATTACHMENT_DEPTH; ++depth) {
			attachment = store.ParentOf(attachment);
			if (attachment == ecs::NULL_ENTITY) break;
			if (store.Get<Transform>(attachment) != nullptr) return attachment;
			point = store.Get<Attachment>(attachment);
			if (point != nullptr) local = point->Frame * local;
		}
		return ecs::NULL_ENTITY;
	}

	core::CFrame ResolveAttachment(const ecs::Store &store, ecs::Entity attachment) {
		core::CFrame local;
		const ecs::Entity part = AttachmentPart(store, attachment, local);
		// An attachment on nothing keeps its local frame, which is what makes it
		// usable as a bare point in space.
		return part == ecs::NULL_ENTITY ? local : store.Get<Transform>(part)->Frame * local;
	}

	bool DrawnCarrier(const ecs::Store &store, ecs::Entity part, core::CFrame &frame) {
		if (store.Has<Rendered>(part)) return RenderFrameOf(store, part, frame);
		const auto *row = store.Get<Transform>(part);
		if (row == nullptr) return false;
		frame = row->Frame;
		return true;
	}

	core::CFrame DrawnAttachment(const ecs::Store &store, ecs::Entity attachment) {
		core::CFrame local, drawn;
		const ecs::Entity part = AttachmentPart(store, attachment, local);
		return part != ecs::NULL_ENTITY && DrawnCarrier(store, part, drawn) ? drawn * local : local;
	}

	bool DrawnParent(const ecs::Store &store, ecs::Entity parent, core::CFrame &frame) {
		if (!store.Has<Attachment>(parent)) return DrawnCarrier(store, parent, frame);
		frame = DrawnAttachment(store, parent);
		return true;
	}

	size_t ResolveAttachments(ecs::Store &store) {
		// Which part each attachment hangs from is a walk up the tree, and an imported place has
		// thousands of attachments that never change parents. So that is kept while the store's
		// layout stands, and a frame only reads the two frames, on every core when there are many.
		struct Hanging {
			ecs::Entity Point;
			// Null for one on nothing.
			ecs::Entity Part;
			// Whether it hangs from the part itself, and not from another attachment.
			bool Straight = false;
		};
		struct Kept {
			std::vector<Hanging> Points;
			// Which points read an entity: the point itself and its part. Sorted.
			std::vector<std::pair<uint64_t, uint32_t>> Reads;
			// Those that every pass looks at. A part of one is a limb, which is posed by a write
			// through a query that nobody counts, or it hangs from another attachment and reads
			// more than two rows.
			std::vector<uint32_t> Loose;
			// Those on bodies. A tick moves them by such a write and reports it only when the step
			// is over, so they are looked at once a world has ticked. An edited one never does.
			std::vector<uint32_t> Bodies;
			uint64_t Identity = 0;
			ecs::RowStamp Rows{};
			uint64_t Parents = 0;
			// The writes that the last pass has seen, zero where nobody counts them.
			uint64_t Transforms = 0;
			uint64_t Attachments = 0;
			bool Valid = false;
		};
		// One per thread, as `ResolveBones` has it.
		thread_local Kept kept;
		static const std::array subjects{
			ecs::Components::Of<Attachment>(),
			ecs::Components::Of<Unpresented>(),
			ecs::Components::Of<Transform>(),
			ecs::Components::Of<CharacterLimb>(),
			ecs::Components::Of<Motion>(),
		};
		const ecs::RowStamp rows = ecs::MembershipStamp(store, subjects);
		const uint64_t parents = store.ComponentMutationVersion(ecs::Components::Of<ecs::Hierarchy>());
		if (!kept.Valid || kept.Identity != store.Identity() || kept.Rows != rows ||
			kept.Parents != parents) {
			ENGINE_DELTA("scene.attachments.points.list");
			kept.Points.clear();
			kept.Reads.clear();
			kept.Loose.clear();
			kept.Bodies.clear();
			kept.Transforms = kept.Attachments = 0;
			// An attachment in storage (`Unpresented`) keeps its last world frame:
			// nothing draws, emits or constrains from it there, and a script read of
			// `WorldCFrame` computes on demand. A ViewportFrame's contents resolve.
			store.Query<const Attachment>().Without<Unpresented>().Each(
				[&store](ecs::Entity entity, const Attachment &) {
					core::CFrame local;
					const ecs::Entity part = AttachmentPart(store, entity, local);
					const auto at = static_cast<uint32_t>(kept.Points.size());
					const bool straight = store.ParentOf(entity) == part;
					kept.Points.push_back({entity, part, straight});
					if (!straight || store.Has<CharacterLimb>(part)) {
						kept.Loose.push_back(at);
						return;
					}
					if (store.Has<Motion>(part)) kept.Bodies.push_back(at);
					kept.Reads.emplace_back(entity.Id, at);
					if (part != ecs::NULL_ENTITY) kept.Reads.emplace_back(part.Id, at);
				}
			);
			std::ranges::sort(kept.Reads);
			kept.Identity = store.Identity();
			kept.Rows = rows;
			kept.Parents = parents;
			kept.Valid = true;
		}
		// Only what reads a row that was written since the last pass can be somewhere else. A camera
		// that flies through a place of thousands of attachments is written for every frame, and
		// none of them reads it.
		const uint64_t transforms = store.ComponentChangeVersion<Transform>();
		const uint64_t attachments = store.ComponentChangeVersion<Attachment>();
		const std::array<std::span<const ecs::Entity>, 2> written{
			transforms == kept.Transforms ? std::span<const ecs::Entity>{}
										  : store.ChangedEntitiesOf<Transform>(),
			attachments == kept.Attachments ? std::span<const ecs::Entity>{}
											: store.ChangedEntitiesOf<Attachment>()
		};
		// Not all of them are named where a tick cleared writes that no pass has seen. And looking
		// up many names is dearer than looking at every point.
		const bool named = kept.Transforms != 0 && kept.Attachments != 0 &&
						   store.ComponentClearedChangeVersion<Transform>() <= kept.Transforms &&
						   store.ComponentClearedChangeVersion<Attachment>() <= kept.Attachments &&
						   written[0].size() + written[1].size() <= kept.Points.size() / 4;
		static thread_local std::vector<uint32_t> asked;
		if (named) {
			asked = kept.Loose;
			if (store.Time().Tick != 0) asked.insert(asked.end(), kept.Bodies.begin(), kept.Bodies.end());
			for (const auto list : written)
				for (const ecs::Entity entity : list)
					for (auto at = std::ranges::lower_bound(kept.Reads, std::pair{entity.Id, uint32_t{0}});
						 at != kept.Reads.end() && at->first == entity.Id;
						 ++at)
						asked.push_back(at->second);
			std::ranges::sort(asked);
			asked.erase(std::unique(asked.begin(), asked.end()), asked.end());
		} else {
			asked.resize(kept.Points.size());
			std::iota(asked.begin(), asked.end(), 0u);
		}

		// **What moved, gathered before anything is written.**
		//
		// This used to write straight through the reference `Each` hands out,
		// which is a direct memory write and not a reported one - so
		// `Attachment.WorldCFrame` and `WorldPosition` could never fire
		// `.Changed`. A script waiting on one waited for ever while the value it
		// was watching moved every frame, which is the worst shape a signal bug
		// has: the property reads correctly, so nothing looks wrong until you
		// notice the callback never ran.
		//
		// **Only the rows that actually moved, which is why the compare is here
		// and not a `MarkAllChanged`.** Reporting every attachment every frame
		// would advance the world's change counter for ever, and two gates are
		// built on an unchanged counter meaning nothing authored has happened -
		// `physics`'s static broadphase and `gui`'s compile. `Store::GetUnobserved`
		// carries that argument at length; this is the other side of it.
		//
		// Exact rather than tolerant. This is a cache of a product the same two
		// inputs produce bit for bit, so anything but equality would be a
		// threshold below which a signal is silently dropped.
		constexpr size_t GRAIN = 512, PARALLEL_MINIMUM = 2048;
		const std::span<const Hanging> points = kept.Points;
		const std::span<const uint32_t> looked = asked;
		const size_t ranges = (looked.size() + GRAIN - 1) / GRAIN;
		static thread_local std::vector<std::vector<std::pair<ecs::Entity, core::CFrame>>> found;
		if (found.size() < ranges) found.resize(ranges);
		parallel::Jobs::For(
			ranges,
			1,
			[&reader = std::as_const(store), points, looked, out = found.data()](size_t first, size_t last) {
				for (size_t range = first; range < last; range++) {
					out[range].clear();
					const size_t end = std::min(looked.size(), (range + 1) * GRAIN);
					for (size_t at = range * GRAIN; at < end; at++) {
						const Hanging &point = points[looked[at]];
						const Attachment *const row = reader.Get<Attachment>(point.Point);
						if (row == nullptr) continue;
						const Transform *const part =
							point.Straight ? reader.Get<Transform>(point.Part) : nullptr;
						const core::CFrame world = part != nullptr ? part->Frame * row->Frame
																   : ResolveAttachment(reader, point.Point);
						if (!Same(world, row->WorldFrame)) out[range].emplace_back(point.Point, world);
					}
				}
			},
			PARALLEL_MINIMUM / GRAIN
		);

		// **Through `GetMutable`, deliberately.** It is the call that reports a
		// write, which is the whole point of this shape - see above.
		for (const auto &moved : std::span(found).first(ranges))
			for (const auto &[entity, world] : moved)
				if (Attachment *point = store.GetMutable<Attachment>(entity)) point->WorldFrame = world;
		kept.Transforms = transforms;
		// Its own writes are of what it works out, so they give it nothing to do.
		kept.Attachments = store.ComponentChangeVersion<Attachment>();

		return points.size();
	}

	ecs::ClassId AttachmentClass() {
		// Through `PartClass` for `CameraClass`'s reason: one registration of the
		// whole tree, whichever class a caller asks for first.
		EnsureClassTree();
		return ecs::Classes::Find(core::Name("Attachment"));
	}
}
