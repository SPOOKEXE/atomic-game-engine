#include "interface/ViewportFrameScene.hpp"
#include "presentation/PresentationSource.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/DrawList.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/capture/SceneTextures.hpp>
#include <engine/render/interface/InterfaceMesh.hpp>
#include <engine/render/interface/ViewportFrames.hpp>
#include <engine/render/presentation/RenderCameras.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace engine::render {

	namespace {
		constexpr uint32_t MAX_VIEWPORT_EDGE = 2048;
		// A bag or a shop shelf shows one frame per item.
		constexpr size_t MAX_VIEWPORT_FRAMES = 64;
		static_assert(VIEWPORT_FRAME_SLOT + MAX_VIEWPORT_FRAMES <= RENDER_CAMERA_SLOT);

		// How dense the interface is taken to be drawn to tell which frames are covered. It is not
		// known here, and too little only finds fewer.
		constexpr float LOOSE_DENSITY = 0.5f;

		// The most frames that get their first picture in one render, so opening
		// a full bag fills over a few frames instead of holding one up.
		constexpr size_t MAX_FIRST_PICTURES = 16;
		constexpr uint64_t MAX_VIEWPORT_TARGET_BYTES = 128ull * 1024ull * 1024ull;
		constexpr uint64_t VIEWPORT_BYTES_PER_PIXEL = 8;
		constexpr int MAX_TREE_DEPTH = 256;

		void CollectViewportDescendants(
			const ecs::Store &store, ecs::Entity parent, int depth, std::vector<scene::DrawInstance> &out
		) {
			if (depth > MAX_TREE_DEPTH) {
				return;
			}

			store.EachChild(parent, [&](ecs::Entity child) {
				// A nested ViewportFrame owns a second miniature world. This pass only
				// collects the root frame's world, so descending would merge two target
				// ownership domains and make its cost unbounded.
				if (store.Get<gui::Viewport>(child) != nullptr) return;
				const auto *transform = store.Get<scene::Transform>(child);
				// A character's root part is hidden this way, and its copy stays so.
				const auto *visual = store.Get<scene::Visual>(child);
				const bool hidden = visual != nullptr && !visual->Visible;
				if (transform != nullptr && !hidden && PresentationSource::IsViewportDrawable(store, child)) {
					out.push_back(
						PresentationSource::MakeDrawInstance(
							store, child, transform->Frame, PresentationSource::LocalTransparencyMode::Ignore
						)
					);
				}

				CollectViewportDescendants(store, child, depth + 1, out);
			});
		}

		uint32_t ScaledEdge(uint32_t edge, float scale, uint32_t maximum) {
			const float validScale = std::isfinite(scale) ? std::clamp(scale, 0.25f, 2.0f) : 1.0f;
			const float requested = std::ceil(static_cast<float>(edge) * validScale);
			return std::clamp(
				static_cast<uint32_t>(
					std::min(requested, static_cast<float>(std::numeric_limits<uint32_t>::max()))
				),
				1u,
				maximum
			);
		}

		uint64_t TargetBytes(uint32_t width, uint32_t height) {
			return static_cast<uint64_t>(width) * static_cast<uint64_t>(height) * VIEWPORT_BYTES_PER_PIXEL;
		}
	}

	void CollectViewportInstances(
		const ecs::Store &store, ecs::Entity viewport, std::vector<scene::DrawInstance> &out
	) {
		CollectViewportDescendants(store, viewport, 0, out);
	}

	size_t ViewportFrames::Render(
		Renderer &renderer,
		ecs::Store &store,
		const gui::DrawList &list,
		size_t firstSlot,
		core::Name owner,
		core::Name worldOwner
	) {
		ENGINE_PROFILE_CAT("viewport frames", core::ProfileCategory::Interface);
		Entries.clear();
		std::vector<std::vector<scene::DrawInstance>> instances;
		std::vector<SceneTarget> targets;
		std::vector<View> views;
		struct PendingCacheCommit {
			size_t Index = 0;
			size_t Slot = 0;
			ecs::Entity Instance;
			uint64_t Signature = 0;
			uint32_t InvalidationRevision = 0;
		};
		std::vector<PendingCacheCommit> pending;
		instances.reserve(std::min(list.Commands.size(), MAX_VIEWPORT_FRAMES));
		targets.reserve(std::min(list.Commands.size(), MAX_VIEWPORT_FRAMES));
		views.reserve(std::min(list.Commands.size(), MAX_VIEWPORT_FRAMES));
		pending.reserve(std::min(list.Commands.size(), MAX_VIEWPORT_FRAMES));
		Entries.reserve(std::min(list.Commands.size(), MAX_VIEWPORT_FRAMES));
		const scene::WorldLighting baseLighting = renderer.CurrentLighting();
		const uint64_t generation = renderer.RenderGeneration() + 1;
		uint64_t targetBytes = 0;
		size_t firstPictures = 0;

		std::vector<const gui::DrawCommand *> shown;
		shown.reserve(std::min(list.Commands.size(), MAX_VIEWPORT_FRAMES));
		std::vector<uint8_t> unseen;
		for (const gui::DrawCommand &command : list.Commands) {
			if (command.Kind != gui::DrawKind::Viewport || command.Transparency >= 1.0f ||
				command.Bounds.Width() <= 0.0f || command.Bounds.Height() <= 0.0f)
				continue;
			// Nobody sees the picture of one behind a menu, or on a sign too far away to be drawn.
			if (unseen.empty()) FindUnseenCommands(list, LOOSE_DENSITY, unseen);
			if (unseen[static_cast<size_t>(&command - list.Commands.data())] != 0) continue;
			if (command.Spatial) {
				const auto *canvas = store.Get<gui::SpatialCanvas>(command.Collector);
				if (canvas != nullptr && !canvas->Visible) continue;
			}
			if (std::any_of(shown.begin(), shown.end(), [&](const gui::DrawCommand *other) {
					return other->Source == command.Source;
				})) {
				continue;
			}
			shown.push_back(&command);
			if (shown.size() == MAX_VIEWPORT_FRAMES) break;
		}

		// A frame keeps the slot that already holds its picture, so scrolling a
		// shelf draws only what came into view. The rest take the lowest free.
		std::vector<size_t> slots(shown.size(), std::numeric_limits<size_t>::max());
		std::array<bool, MAX_VIEWPORT_FRAMES> taken{};
		for (size_t index = 0; index < shown.size(); index++) {
			for (const CachedTarget &target : Targets) {
				if (target.Slot < firstSlot || target.Slot - firstSlot >= MAX_VIEWPORT_FRAMES ||
					!target.Owner.Owns(shown[index]->Source.Id))
					continue;
				slots[index] = target.Slot;
				taken[target.Slot - firstSlot] = true;
				break;
			}
		}
		for (size_t index = 0, free = 0; index < shown.size(); index++) {
			if (slots[index] != std::numeric_limits<size_t>::max()) continue;
			while (taken[free])
				free++;
			slots[index] = firstSlot + free;
			taken[free] = true;
		}

		for (size_t shownIndex = 0; shownIndex < shown.size(); shownIndex++) {
			const gui::DrawCommand &command = *shown[shownIndex];
			const size_t slot = slots[shownIndex];

			const auto *viewport = store.Get<gui::Viewport>(command.Source);
			const auto *placement =
				viewport != nullptr ? store.Get<scene::Transform>(viewport->CurrentCamera) : nullptr;
			const auto *lens =
				viewport != nullptr ? store.Get<scene::Camera>(viewport->CurrentCamera) : nullptr;
			if (viewport == nullptr || placement == nullptr || lens == nullptr) {
				continue;
			}

			const uint32_t width = std::clamp(
				static_cast<uint32_t>(std::ceil(std::max(command.Bounds.Width(), 1.0f))),
				1u,
				MAX_VIEWPORT_EDGE
			);
			const uint32_t height = std::clamp(
				static_cast<uint32_t>(std::ceil(std::max(command.Bounds.Height(), 1.0f))),
				1u,
				MAX_VIEWPORT_EDGE
			);
			const uint32_t rawImageWidth =
				lens->ImageWidth > 0 && lens->ImageHeight > 0 ? lens->ImageWidth : width;
			const uint32_t rawImageHeight =
				lens->ImageWidth > 0 && lens->ImageHeight > 0 ? lens->ImageHeight : height;
			const uint32_t maxWidth = lens->MaxImageWidth == 0 ? MAX_VIEWPORT_EDGE : lens->MaxImageWidth;
			const uint32_t maxHeight = lens->MaxImageHeight == 0 ? MAX_VIEWPORT_EDGE : lens->MaxImageHeight;
			const uint32_t imageWidth =
				ScaledEdge(rawImageWidth, viewport->ResolutionScale, std::min(maxWidth, MAX_VIEWPORT_EDGE));
			const uint32_t imageHeight =
				ScaledEdge(rawImageHeight, viewport->ResolutionScale, std::min(maxHeight, MAX_VIEWPORT_EDGE));
			if (TargetBytes(imageWidth, imageHeight) > MAX_VIEWPORT_TARGET_BYTES - targetBytes) continue;

			auto target = std::find_if(Targets.begin(), Targets.end(), [&](const CachedTarget &entry) {
				return entry.Slot == slot;
			});
			const bool ownsTarget = target != Targets.end() && target->Owner.Owns(command.Source.Id);
			if (!ownsTarget && firstPictures++ >= MAX_FIRST_PICTURES) continue;
			instances.emplace_back();
			CollectViewportInstances(store, command.Source, instances.back());
			targets.push_back({std::clamp(imageWidth, 1u, maxWidth), std::clamp(imageHeight, 1u, maxHeight)});

			View view;
			view.CameraFrame = placement->Frame;
			view.Camera = *lens;
			view.Instances = instances.back();
			view.Target = &targets.back();
			view.Slot = slot;
			// Each ViewportFrame owns a miniature scene rooted at itself. Two
			// frames in the same Store are not two cameras on one world, so their
			// world-scoped shadow work must not be shared.
			view.World = command.Source.Id;
			view.WorldName = worldOwner.IsValid() ? worldOwner
							 : owner.IsValid()	  ? owner
												  : core::Name("render.viewport-frame");
			view.ContentOwner = owner;
			view.Lighting = baseLighting;
			view.Lighting.Direction = viewport->LightDirection;
			view.Lighting.Ambient = viewport->Ambient;
			view.Lighting.Direct = viewport->LightColor;
			view.OverrideLighting = true;
			// A frame shows its models and whatever the interface put behind them,
			// never the sky, air or clouds of the world it belongs to.
			view.Lighting.EnvironmentState = {};
			view.TransparentBackground = true;
			ScenePresentationState presentation;
			presentation.Lighting = baseLighting;
			presentation.Resources = renderer.ResourceRevision();
			uint64_t signature = ScenePresentationSignature(view, presentation);
			signature =
				scene::MixSignature(signature, ViewportPresentationSignature(imageWidth, imageHeight));
			signature = scene::MixSignature(signature, slot);

			auto cached = std::find_if(Cached.begin(), Cached.end(), [&](const CachedViewport &entry) {
				return entry.Instance == command.Source;
			});
			if (cached == Cached.end()) {
				if (Cached.size() >= MAX_VIEWPORT_FRAMES) {
					cached = std::min_element(
						Cached.begin(),
						Cached.end(),
						[](const CachedViewport &left, const CachedViewport &right) {
							return left.LastSeenGeneration < right.LastSeenGeneration;
						}
					);
					*cached =
						CachedViewport{.Instance = command.Source, .Cache = {}, .LastSeenGeneration = 0};
				} else {
					Cached.push_back(
						CachedViewport{.Instance = command.Source, .Cache = {}, .LastSeenGeneration = 0}
					);
					cached = std::prev(Cached.end());
				}
			}
			if (ownsTarget) target->LastSeenGeneration = generation;
			const bool update = !ownsTarget || cached->Cache.NeedsRender(
												   viewport->UpdateMode,
												   viewport->UpdateEveryFrames,
												   viewport->InvalidationRevision,
												   signature,
												   generation
											   );
			cached->LastSeenGeneration = generation;
			const size_t cachedIndex = static_cast<size_t>(cached - Cached.begin());
			if (update)
				pending.push_back(
					{cachedIndex, slot, command.Source, signature, viewport->InvalidationRevision}
				);
			view.Damage.Scene = update;
			view.Damage.Objects = update;
			view.Damage.Environment = update;
			view.Damage.Particles = update;
			view.Damage.Portals = update;
			// A finished picture that nothing changed needs no work at all. Until
			// the newest one is published the view is submitted, which copies it.
			if (update || renderer.SceneTextureGeneration(slot) < target->Owner.WriteGeneration)
				views.push_back(view);
			targetBytes += TargetBytes(imageWidth, imageHeight);

			Entries.push_back(
				Entry{
					command.Source,
					slot,
					nullptr,
					core::Vector2{1.0f, 1.0f},
					width,
					height,
				}
			);
		}

		const FrameResult result =
			views.empty() ? FrameResult{} : renderer.Render(views, EmptyOverlay, nullptr, false);
		if (result.Submitted) {
			for (const PendingCacheCommit &commit : pending) {
				Cached[commit.Index].Cache.Commit(commit.Signature, generation, commit.InvalidationRevision);
				auto target = std::find_if(Targets.begin(), Targets.end(), [&](const CachedTarget &entry) {
					return entry.Slot == commit.Slot;
				});
				if (target == Targets.end()) {
					if (Targets.size() >= MAX_VIEWPORT_FRAMES) {
						target = std::min_element(
							Targets.begin(),
							Targets.end(),
							[](const CachedTarget &left, const CachedTarget &right) {
								return left.LastSeenGeneration < right.LastSeenGeneration;
							}
						);
					} else {
						Targets.push_back(
							CachedTarget{
								.Slot = commit.Slot,
								.Owner = {},
								.LastSeenGeneration = 0,
							}
						);
						target = std::prev(Targets.end());
					}
				}
				target->Owner.Commit(commit.Instance.Id, generation);
				target->LastSeenGeneration = generation;
			}
		}
		for (Entry &entry : Entries) {
			const auto drawn = std::find_if(Targets.begin(), Targets.end(), [&](const CachedTarget &target) {
				return target.Slot == entry.Slot;
			});
			// A failed submit, or one still running on the device, leaves another
			// frame's image in this slot. Present only the owner's own pixels.
			if (drawn == Targets.end() || !drawn->Owner.Owns(entry.Instance.Id) ||
				renderer.SceneTextureGeneration(entry.Slot) < drawn->Owner.FirstGeneration)
				continue;
			const SceneExtent extent = render::SceneTextureExtent(renderer, entry.Slot);
			entry.Texture = renderer.SceneTexture(entry.Slot);
			entry.UVMax = core::Vector2{extent.U, extent.V};
		}
		size_t used = 0;
		for (const size_t slot : slots)
			used = std::max(used, slot - firstSlot + 1);
		return used;
	}

	InterfaceImage ViewportFrames::Resolve(ecs::Entity instance) const {
		const auto found = std::find_if(Entries.begin(), Entries.end(), [&](const Entry &entry) {
			return entry.Instance == instance;
		});
		if (found == Entries.end()) {
			return {};
		}

		InterfaceImage image;
		image.Texture = found->Texture;
		image.UVMax = found->UVMax;
		image.Width = found->Width;
		image.Height = found->Height;
		return image;
	}
}
