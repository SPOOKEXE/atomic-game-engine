#include "RendererAccess.hpp"
#include "RendererState.hpp"

#include <engine/assets/Texture.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/resources/EditableImages.hpp>
#include <engine/scene/content/TileSets.hpp>
#include <engine/scene/editable/EditableImage.hpp>
#include <engine/scene/editable/ImageGraph.hpp>

#include <algorithm>
#include <cstring>
#include <iterator>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace engine::render {

	namespace {
		// The resident format matching an editable image's RGB interpretation.
		engine::assets::TextureFormat EditableTextureFormat(const engine::scene::EditableImage &image) {
			return image.Space == engine::scene::EditableImageSpace::SRGB
					   ? engine::assets::TextureFormat::RGBA8
					   : engine::assets::TextureFormat::RGBA8_LINEAR;
		}

		// `Renderer::AddTexture` for an editable image, uploading straight from
		// the world's own pixels rather than a `BuildTextureData` copy of them.
		bool AddEditableTexture(
			Renderer &renderer,
			const core::Name &name,
			const engine::scene::EditableImage &image,
			core::Name owner
		) {
			auto &State = RendererAccess::State(renderer);
			if (State == nullptr || State->Device == nullptr) return false;
			engine::assets::TextureData shape;
			shape.Width = image.Width;
			shape.Height = image.Height;
			shape.Format = EditableTextureFormat(image);
			// The next picture of an image goes into the texture of the one before.
			if (!State->Textures.Refill(name, shape, std::as_bytes(std::span(image.Pixels)), owner))
				return false;
			++State->ResourceEpoch;
			return true;
		}
	}

	void EditableImageUploader::ReleaseGone(
		UploadScope &scope, engine::ecs::Store &store, Renderer &renderer, size_t live
	) {
		++scope.SinceNames;
		if (!scope.Gone.empty() &&
			scope.SinceNames >= std::max(NAMES_EVERY, store.EntityCount() / NAMES_SHARE)) {
			ENGINE_PROFILE_CAT("editable images named", core::ProfileCategory::Images);
			ENGINE_DELTA("render.images.editable.names");
			scope.SinceNames = 0;
			std::unordered_set<uint32_t> spare;
			for (const auto &[entity, name] : scope.Gone)
				spare.insert(name.Id());
			// The images a text names somewhere in it.
			const auto within = [&](std::string_view text) {
				if (text.empty()) return;
				for (const auto &[entity, name] : scope.Gone)
					if (text.find(name.Text()) != std::string_view::npos) spare.erase(name.Id());
			};
			// Any class may show an image, so every property that holds a name is read.
			// Most hold the same few, and the text of each is looked at once.
			std::unordered_map<uint32_t, std::vector<const ecs::PropertyDescriptor *>> naming;
			std::vector<bool> seen;
			const auto named = [&](core::Name name) {
				if (!name.IsValid() || (name.Id() < seen.size() && seen[name.Id()])) return;
				if (name.Id() >= seen.size()) seen.resize(size_t{name.Id()} + 1);
				seen[name.Id()] = true;
				spare.erase(name.Id());
				// One slot can hold the names of many tiles or layers.
				if (scene::IsTileSet(name.Text()) || scene::IsLayerSet(name.Text())) within(name.Text());
			};
			store.EachEntity([&](ecs::Entity entity) {
				const ecs::ClassId kind = store.ClassOf(entity);
				if (!kind.IsValid() || spare.empty()) return;
				const auto [found, added] = naming.try_emplace(kind.Index);
				if (added)
					for (const ecs::PropertyDescriptor &property : store.PropertiesOf(entity))
						if (property.Type == ecs::PropertyType::Name && property.Size == sizeof(core::Name))
							found->second.push_back(&property);
				for (const ecs::PropertyDescriptor *const property : found->second) {
					core::Name name;
					if (store.GetProperty(entity, *property, &name, sizeof(name))) named(name);
				}
			});
			// An image graph takes its pictures by what it was told and by what it says.
			store.Each<const scene::ImageGraph>([&](ecs::Entity, const scene::ImageGraph &graph) {
				within(graph.Document);
				for (const scene::ImageGraphInput &input : graph.Inputs)
					within(input.String);
			});
			std::erase_if(scope.Gone, [&](const auto &gone) {
				if (!spare.contains(gone.second.Id())) return false;
				// Two worlds of one owner that count their entities alike share the image.
				if (std::ranges::none_of(Scopes, [&](const UploadScope &other) {
						return &other != &scope && other.Owner == scope.Owner &&
							   other.Revisions.contains(gone.first);
					}))
					(void)renderer.DropTexture(gone.second, scope.Owner);
				return true;
			});
		}
		if (live == scope.Revisions.size()) return;
		// Not before the next refresh: this frame's view may be collected already.
		std::erase_if(scope.Revisions, [&](const auto &held) {
			if (store.Get<engine::scene::EditableImage>(ecs::Entity(held.first)) != nullptr) return false;
			scope.Gone.emplace_back(held.first, held.second.Name);
			return true;
		});
	}

	EditableImagePackingSupport EditableImagePackingSupportOf(const engine::scene::EditableImage &image) {
		constexpr uint8_t imageAttributes =
			static_cast<uint8_t>(engine::scene::EditablePackingAttribute::Colour) |
			static_cast<uint8_t>(engine::scene::EditablePackingAttribute::Alpha);
		if (image.Packing.Attributes == 0 || (image.Packing.Attributes & ~imageAttributes) != 0)
			return image.Packing.Attributes == 0 &&
						   image.Packing.Format == engine::scene::EditablePackingFormat::Float32
					   ? EditableImagePackingSupport::NativeRGBA8
					   : EditableImagePackingSupport::UnsupportedAttributes;
		if (image.Packing.Format == engine::scene::EditablePackingFormat::Float32)
			return EditableImagePackingSupport::NativeRGBA8;
		return EditableImagePackingSupport::UnsupportedFormat;
	}

	engine::assets::TextureData BuildTextureData(const engine::scene::EditableImage &image) {
		engine::assets::TextureData built;
		built.Width = image.Width;
		built.Height = image.Height;
		built.Format = EditableTextureFormat(image);

		// **A copy, not a conversion** - `scene::EditableImage::Pixels` is
		// already row-major RGBA8 top row first, `assets::TextureData::
		// Pixels`'s own layout. `std::byte` and `uint8_t` are both one byte
		// with the same alignment, so this is the same bytes read through
		// the type the render tier expects them as.
		built.Pixels.resize(image.Pixels.size());
		std::memcpy(built.Pixels.data(), image.Pixels.data(), image.Pixels.size());

		return built;
	}

	size_t EditableImageUploader::Refresh(
		engine::ecs::Store &store, engine::render::Renderer &renderer, core::Name owner
	) {
		auto foundScope = std::find_if(Scopes.begin(), Scopes.end(), [&](const UploadScope &scope) {
			return scope.World == store.Identity() && scope.Owner == owner;
		});
		if (foundScope == Scopes.end()) {
			Scopes.push_back({store.Identity(), owner, {}, {}, {}});
			foundScope = std::prev(Scopes.end());
		}
		auto &uploadedRevisions = foundScope->Revisions;
		const auto &state = RendererAccess::State(renderer);
		const size_t budget = state == nullptr ? 0 : state->Textures.UploadPerFrame();
		std::unordered_set<uint64_t> waited = std::move(foundScope->Waiting);
		foundScope->Waiting.clear();
		size_t uploaded = 0;
		size_t spent = 0;
		const size_t held = uploadedRevisions.size();
		size_t live = 0;

		const auto offer = [&](engine::ecs::Entity entity, const engine::scene::EditableImage &image) {
			UploadScope::Revision revision{
				image.Revision, image.Packing.Revision, static_cast<uint8_t>(image.Space), {}
			};
			const auto found = uploadedRevisions.find(entity.Id);
			if (found != uploadedRevisions.end()) ++live;
			if (found != uploadedRevisions.end() && found->second == revision) {
				return;
			}
			revision.Name = engine::scene::EditableImageContentName(store, entity);
			if (EditableImagePackingSupportOf(image) != EditableImagePackingSupport::NativeRGBA8) {
				uploadedRevisions[entity.Id] = revision;
				return;
			}
			if (budget != 0 && spent != 0 && image.Pixels.size() > budget - std::min(spent, budget)) {
				foundScope->Waiting.insert(entity.Id);
				return;
			}
			spent += image.Pixels.size();

			ENGINE_PROFILE_CAT("editable image upload", core::ProfileCategory::Images);
			ENGINE_DELTA("render.images.editable.upload");
			if (AddEditableTexture(renderer, revision.Name, image, owner)) {
				uploaded++;
			}
			// **Stamped whether or not the renderer took it.** A refusal is the
			// texture table being full, and asking again next frame copies the
			// whole image again to be refused again: a hundred 4096-square
			// images over budget froze the editor doing exactly that. The
			// drawable shows the missing-texture marker, and the next edit to
			// the image is a new revision and therefore a new attempt.
			uploadedRevisions[entity.Id] = revision;
		};

		// Images deferred by the last call go first, so one image edited every
		// frame cannot hold the rest back for good.
		if (!waited.empty())
			store.Each<const engine::scene::EditableImage>([&](engine::ecs::Entity entity,
															   const engine::scene::EditableImage &image) {
				if (waited.contains(entity.Id)) offer(entity, image);
			});
		store.Each<const engine::scene::EditableImage>([&](engine::ecs::Entity entity,
														   const engine::scene::EditableImage &image) {
			if (!waited.contains(entity.Id)) offer(entity, image);
		});
		// Those added just now are not among the ones held before.
		ReleaseGone(*foundScope, store, renderer, live + (uploadedRevisions.size() - held));

		core::FrameGraph::Count(
			"editable images uploaded", core::ProfileCategory::Images, static_cast<double>(uploaded)
		);
		core::FrameGraph::Count(
			"editable bytes uploaded", core::ProfileCategory::Images, static_cast<double>(spent)
		);
		return uploaded;
	}
	void EditableImageUploader::ForgetWorld(uint64_t identity) {
		std::erase_if(Scopes, [identity](const UploadScope &scope) { return scope.World == identity; });
	}

	void EditableImageUploader::ForgetOwner(core::Name owner) {
		std::erase_if(Scopes, [owner](const UploadScope &scope) { return scope.Owner == owner; });
	}

}
