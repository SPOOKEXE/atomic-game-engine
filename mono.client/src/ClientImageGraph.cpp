#include <algorithm>
#include <client/Client.hpp>
#include <functional>
#include <vector>

namespace client {
	void Client::RefreshImageGraphs(ContentSession &content, std::span<const engine::world::WorldId> worlds) {
		using namespace engine;
		std::vector<ImageGraphWorld> shown;
		shown.reserve(worlds.size());
		for (const auto world : worlds) {
			const auto owner = Universe_->NameOf(world);
			const auto references = content.GraphReferences.find(owner.Id());
			shown.push_back(
				{world,
				 owner,
				 owner,
				 references == content.GraphReferences.end() ? std::span<const core::Name>{}
															 : std::span<const core::Name>(references->second)}
			);
		}
		std::erase_if(content.GraphReferences, [&](const auto &entry) {
			return std::ranges::none_of(shown, [&](const auto &world) {
				return world.Owner.Id() == entry.first;
			});
		});
		const std::function<void(core::Name, core::Name)> request =
			[this, &content](core::Name asset, core::Name owner) { RequestAsset(content, asset, owner); };
		VisualResourcesChanged = content.Graphs.Refresh(
									 {.Worlds = *Universe_,
									  .Renderer = Renderer,
									  .Meshes = ImageGraphMeshes,
									  .Content = content.GraphContent,
									  .Request = request},
									 shown
								 ) ||
								 VisualResourcesChanged;
	}
}
