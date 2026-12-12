#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/ImageLoads.hpp>

namespace engine::gui {

	bool RefreshLoadedImages(
		ecs::Store &store, uint64_t contentRevision, const std::function<bool(core::Name)> &held
	) {
		store.Observe<Picture>();
		const uint64_t changes = store.ComponentChangeVersion<Picture>();
		const uint64_t members = store.ComponentMembershipVersion<Picture>();
		if (const auto *known = store.Resource<LoadedImages>();
			known != nullptr && known->PictureChanges == changes && known->PictureMembers == members &&
			known->ContentRevision == contentRevision) {
			return false;
		}

		LoadedImages next;
		next.PictureChanges = changes;
		next.PictureMembers = members;
		next.ContentRevision = contentRevision;
		std::unordered_set<uint32_t> asked;
		const auto ask = [&](core::Name image) {
			if (image.IsValid() && asked.insert(image.Id()).second && held(image)) {
				next.Names.insert(image.Id());
			}
		};
		store.Each<const Picture>([&](ecs::Entity, const Picture &picture) {
			ask(picture.Image);
			ask(picture.HoverImage);
			ask(picture.PressedImage);
		});
		store.SetResource(next);
		return true;
	}

	bool IsImageLoaded(const ecs::Store &store, core::Name image) {
		const auto *known = store.Resource<LoadedImages>();
		return known != nullptr && image.IsValid() && known->Names.contains(image.Id());
	}
}
