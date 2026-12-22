#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "portal/DoorwayImage.hpp"
#include "portal/WormholeLens.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/interface/Overlay.hpp>
#include <engine/render/portal/DoorwayPictures.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>

#include <algorithm>
#include <limits>
#include <string>

namespace engine::render {
	namespace {
		// Pictures grow in steps of this many pixels a side, and keep the size
		// they have until it is this many steps too large, so walking up to a
		// doorway does not make a new texture with every step.
		constexpr uint32_t SIZE_STEP = 64;
		constexpr uint32_t SPARE_STEPS = 2;
		// A doorway showing fewer pixels than this keeps the picture it has.
		constexpr uint64_t LEAST_PIXELS = 16;
		// Pictures nobody looked for in this many frames are dropped.
		constexpr uint64_t KEPT_FRAMES = 120;

		uint32_t SideFor(int32_t wanted, uint32_t held, uint32_t display) {
			const uint32_t least = std::max(uint32_t(std::max(wanted, 1)), 1u);
			const uint32_t fitted = (least + SIZE_STEP - 1) / SIZE_STEP * SIZE_STEP;
			const bool keeps = held >= least && held <= fitted + SPARE_STEPS * SIZE_STEP;
			return std::min(keeps ? held : fitted, display);
		}

		PixelRect Overlap(const PixelRect &a, const PixelRect &b) {
			const int32_t left = std::max(a.X, b.X);
			const int32_t top = std::max(a.Y, b.Y);
			const int32_t right = std::min(a.X + a.Width, b.X + b.Width);
			const int32_t bottom = std::min(a.Y + a.Height, b.Y + b.Height);
			return {left, top, std::max(right - left, 0), std::max(bottom - top, 0)};
		}
	}

	bool TakesDoorwayPicture(const scene::WormholeState &pair) {
		return IsFlatOpening(pair);
	}

	size_t PlanDoorways(
		const DoorwayFrame &frame,
		const std::function<std::array<uint32_t, 2>(size_t from, uint64_t mouth)> &held,
		std::span<DoorwayShot> out
	) {
		if (frame.EyeWorld >= frame.Worlds.size() || frame.Width == 0 || frame.Height == 0 || out.empty())
			return 0;
		// An eye still to look from: the world it is in, the pixels it covers,
		// and the plane it was carried through.
		struct Eye {
			size_t World = 0;
			core::CFrame Camera;
			PixelRect Rect;
			glm::vec4 Plane{0.0f};
		};
		std::vector<Eye> eyes{
			{frame.EyeWorld, frame.Camera, {0, 0, int32_t(frame.Width), int32_t(frame.Height)}, {}}
		};
		size_t count = 0;
		for (uint32_t depth = 0; !eyes.empty() && count < out.size(); ++depth) {
			struct Seen {
				DoorwayShot Shot;
				Eye Beyond;
			};
			std::vector<Seen> level;
			for (const Eye &eye : eyes) {
				for (const scene::WormholeState &pair : frame.Worlds[eye.World].Pairs) {
					if (pair.RemoteSide > 1 || !pair.RemoteWorld.IsValid() || !IsFlatOpening(pair)) continue;
					const auto into = std::ranges::find(frame.Worlds, pair.RemoteWorld, &DoorwayWorld::Name);
					if (into == frame.Worlds.end()) continue;
					const size_t mouth = 1 - pair.RemoteSide;
					const core::CFrame &placed = mouth == 0 ? pair.FrameA : pair.FrameB;
					const uint64_t entity = mouth == 0 ? pair.EntityA : pair.EntityB;
					if (!StandsPast(eye.Plane, placed.Position)) continue;
					const auto taken = [&](const DoorwayShot &shot) {
						return shot.From == eye.World && shot.Mouth == entity;
					};
					if (std::any_of(out.begin(), out.begin() + count, taken)) continue;
					const DoorwayView view = ViewThroughDoorway(
						pair, mouth, eye.Camera, frame.Projection, frame.Width, frame.Height
					);
					const PixelRect rect = Overlap(view.Rect, eye.Rect);
					const uint64_t pixels = uint64_t(rect.Width) * uint64_t(rect.Height);
					if (pixels < LEAST_PIXELS) continue;

					Seen seen;
					DoorwayShot &shot = seen.Shot;
					shot.From = eye.World;
					shot.Into = size_t(into - frame.Worlds.begin());
					shot.Mouth = entity;
					shot.Depth = depth;
					shot.Eye = view.Camera;
					shot.Away = (mouth == 0 ? pair.FrameB : pair.FrameA)
									.PointToObjectSpace(view.Camera.Position)
									.Magnitude();
					shot.Pixels = pixels;
					const std::array<uint32_t, 2> now =
						held ? held(eye.World, entity) : std::array<uint32_t, 2>{};
					shot.Width = SideFor(rect.Width, now[0], frame.Width);
					shot.Height = SideFor(rect.Height, now[1], frame.Height);
					shot.Left = std::min(rect.X, int32_t(frame.Width - shot.Width));
					shot.Top = std::min(rect.Y, int32_t(frame.Height - shot.Height));
					const glm::mat4 narrow = NarrowTo(
						{shot.Left, shot.Top, int32_t(shot.Width), int32_t(shot.Height)},
						frame.Width,
						frame.Height
					);
					shot.Projection = narrow * view.Projection;
					shot.Plane = view.Plane;
					shot.FromWorld =
						narrow * scene::ResolveSurfaceCamera(eye.Camera, frame.Projection).ViewProjection;
					seen.Beyond = {shot.Into, view.Camera, rect, view.Plane};
					level.push_back(seen);
				}
			}
			std::ranges::stable_sort(level, std::greater{}, [](const Seen &seen) {
				return seen.Shot.Pixels;
			});
			eyes.clear();
			for (const Seen &seen : level) {
				if (count == out.size()) break;
				// Two doorways into one world show the same doorways there; the
				// larger view of one is the one kept.
				const bool again = std::any_of(out.begin(), out.begin() + count, [&](const auto &shot) {
					return shot.From == seen.Shot.From && shot.Mouth == seen.Shot.Mouth;
				});
				if (again) continue;
				out[count++] = seen.Shot;
				eyes.push_back(seen.Beyond);
			}
		}
		return count;
	}

	size_t DoorwayPictures::Draw(Renderer &renderer, const DoorwayFrame &frame, const Bind &bind) {
		ENGINE_PROFILE_CAT("doorway pictures", core::ProfileCategory::Portals);
		++Frame;
		std::array<DoorwayShot, MAX_DOORWAY_PICTURES> shots{};
		const auto entryOf = [&](core::Name from, uint64_t mouth) {
			return std::ranges::find_if(Entries, [&](const Entry &entry) {
				return entry.From == from && entry.Mouth == mouth;
			});
		};
		const size_t planned = PlanDoorways(
			frame,
			[&](size_t from, uint64_t mouth) -> std::array<uint32_t, 2> {
				const auto entry = entryOf(frame.Worlds[from].Name, mouth);
				if (entry == Entries.end()) return {};
				return {entry->Width, entry->Height};
			},
			shots
		);
		for (Entry &entry : Entries)
			entry.Picture.EyeSlot = DoorwayPicture::NO_EYE;
		if (planned != 0 && !Installed) {
			Installed = InstallDoorwayPipeline(renderer);
			if (!Installed) {
				ENGINE_WARN("doorway pictures: the renderer refused their pipeline");
				return 0;
			}
		}
		for (size_t index = 0; index < planned; ++index)
			if (const auto entry = entryOf(frame.Worlds[shots[index].From].Name, shots[index].Mouth);
				entry != Entries.end())
				entry->WantedFrame = Frame;

		// Room for the new ones: what was not looked for longest goes first.
		std::array<Entry *, MAX_DOORWAY_PICTURES> wanted{};
		const auto drop = [&](const Entry &entry) { DropDoorwayImage(renderer, entry.Image); };
		std::erase_if(Entries, [&](const Entry &entry) {
			if (entry.WantedFrame + KEPT_FRAMES >= Frame) return false;
			drop(entry);
			return true;
		});
		Entries.reserve(MAX_DOORWAY_PICTURES);
		for (size_t index = 0; index < planned; ++index) {
			const core::Name from = frame.Worlds[shots[index].From].Name;
			if (entryOf(from, shots[index].Mouth) != Entries.end()) continue;
			if (Entries.size() == MAX_DOORWAY_PICTURES) {
				const auto oldest = std::ranges::min_element(Entries, {}, &Entry::WantedFrame);
				if (oldest->WantedFrame == Frame) break;
				drop(*oldest);
				Entries.erase(oldest);
			}
			Entry entry;
			entry.From = from;
			entry.Mouth = shots[index].Mouth;
			entry.WantedFrame = Frame;
			entry.Slot = DOORWAY_PICTURE_SLOT;
			while (std::ranges::any_of(Entries, [&](const Entry &e) { return e.Slot == entry.Slot; }))
				++entry.Slot;
			entry.Image = AddDoorwayImage(renderer);
			Entries.push_back(entry);
		}
		for (size_t index = 0; index < planned; ++index)
			if (const auto entry = entryOf(frame.Worlds[shots[index].From].Name, shots[index].Mouth);
				entry != Entries.end())
				wanted[index] = &*entry;

		// Doorways inside pictures take turns, the ones never drawn first.
		std::array<size_t, MAX_DOORWAY_PICTURES> inner{};
		size_t inners = 0;
		for (size_t index = 0; index < planned; ++index)
			if (shots[index].Depth != 0 && wanted[index]) inner[inners++] = index;
		std::stable_sort(inner.begin(), inner.begin() + inners, [&](size_t left, size_t right) {
			return wanted[left]->DrawnFrame < wanted[right]->DrawnFrame;
		});
		const auto turn = [&](size_t index) {
			const auto end = inner.begin() + std::min(inners, MAX_INNER_DOORWAY_DRAWS);
			return shots[index].Depth == 0 || std::find(inner.begin(), end, index) != end;
		};

		Publish();
		size_t drawn = 0;
		uint64_t pixels = 0;
		OverlayImage nothing;
		for (size_t index = planned; index-- > 0;) {
			Entry *entry = wanted[index];
			if (!entry || !turn(index)) continue;
			const DoorwayShot &shot = shots[index];
			const SceneTarget target{shot.Width, shot.Height};
			View view;
			view.CameraFrame = shot.Eye;
			view.Camera = frame.Lens;
			view.Projection = shot.Projection;
			view.Target = &target;
			view.Slot = entry->Slot;
			const Bound bound = bind(shot.Into, view);
			if (!bound.Ready) continue;
			view.Pipeline = DoorwayPipeline();
			view.DoorwayImage = entry->Image;
			view.DoorwayPlane = shot.Plane;
			view.DoorwayPictures = In(frame.Worlds[shot.Into].Name);
			view.OverrideLighting = true;
			// The eye is outside, whatever that world's own camera rides.
			view.Lighting.WormholeEye = {};
			if (const float reach = frame.Worlds[shot.Into].Reach; reach > 0.0f)
				view.EdgeFade = shot.Away + glm::vec2(reach * 0.75f, reach);
			view.Damage.Scene = true;
			const uint64_t signature = ScenePresentationSignature(
				view,
				{.Lighting = view.Lighting,
				 .Animation = renderer.DrawnAnimationSignature(bound.Seconds),
				 .Resources = bound.Signature ^ renderer.ResourceRevision(),
				 .PostProcess = {}}
			);
			// Bodies and particles on the device move without a word to the host.
			const bool moves = !view.Particles.empty() || view.GpuParticles || !view.Bodies.empty() ||
							   !view.WeatherParticles.empty() || renderer.HasPendingWeatherWork(view.World);
			if (entry->Revision != 0 && !moves && entry->Signature == signature &&
				entry->Width == shot.Width && entry->Height == shot.Height) {
				entry->DrawnFrame = Frame;
				if (shot.Depth == 0) entry->Picture.EyeSlot = frame.EyeSlot;
				Publish();
				continue;
			}
			renderer.SetAnimationTime(bound.Seconds);
			const FrameResult result = renderer.Render(std::span(&view, 1), nothing, bound.Interface, false);
			if (!result.Submitted || !DoorwayImageReady(renderer, entry->Image)) continue;
			entry->Width = shot.Width;
			entry->Height = shot.Height;
			entry->Revision = ++Revision;
			entry->DrawnFrame = Frame;
			entry->Signature = signature;
			DoorwayPicture &picture = entry->Picture;
			picture.Mouth = shot.Mouth;
			picture.Image = entry->Image;
			picture.Revision = entry->Revision;
			picture.FromWorld = shot.FromWorld;
			picture.EyeSlot = shot.Depth == 0 ? frame.EyeSlot : DoorwayPicture::NO_EYE;
			picture.Scale = {
				float(frame.Width) / float(shot.Width), float(frame.Height) / float(shot.Height)
			};
			picture.Offset = {-float(shot.Left) / float(shot.Width), -float(shot.Top) / float(shot.Height)};
			++drawn;
			pixels += uint64_t(shot.Width) * shot.Height;
			// The next view may look at this one.
			Publish();
		}
		core::Metrics::Count("render.doorway.pictures", double(drawn));
		core::Metrics::Count("render.doorway.pixels", double(pixels));
		core::Metrics::SetGauge("render.doorway.held", double(Entries.size()));
		return drawn;
	}

	void DoorwayPictures::Publish() {
		for (Room &room : Rooms)
			room.Pictures.clear();
		for (const Entry &entry : Entries) {
			if (entry.Revision == 0) continue;
			auto room = std::ranges::find(Rooms, entry.From, &Room::Name);
			if (room == Rooms.end()) room = Rooms.insert(Rooms.end(), {entry.From, {}});
			room->Pictures.push_back(entry.Picture);
		}
		std::erase_if(Rooms, [](const Room &room) { return room.Pictures.empty(); });
	}

	std::span<const DoorwayPicture> DoorwayPictures::In(core::Name name) const {
		const auto room = std::ranges::find(Rooms, name, &Room::Name);
		return room == Rooms.end() ? std::span<const DoorwayPicture>{} : room->Pictures;
	}

	void DoorwayPictures::Clear(Renderer &renderer) {
		for (const Entry &entry : Entries)
			DropDoorwayImage(renderer, entry.Image);
		Entries.clear();
		Rooms.clear();
		Installed = false;
	}

	core::Name DoorwayPipeline() {
		static const core::Name NAME("doorway-picture");
		return NAME;
	}

	core::Name DoorwayCaptureNode() {
		static const core::Name NAME("doorway-picture-export");
		return NAME;
	}

	bool InstallDoorwayPipeline(Renderer &renderer) {
		graph::PipelineDocument document = graph::FlatDocument(graph::DefaultWorldHdrDocument());
		document.Record(
			{.Kind = graph::EditKind::AddNode,
			 .Name = DoorwayCaptureNode(),
			 .NodeKind = core::Name("capture"),
			 .Scope = graph::NodeScope::Frame}
		);
		document.Record(
			{.Kind = graph::EditKind::Reads, .Target = core::Name("lens-b"), .Key = core::Name("source")}
		);
		graph::RenderGraph pipeline;
		core::Name offender;
		return graph::Build(document, pipeline, offender) == graph::PipelineDocumentStatus::Ok &&
			   renderer.SetPipeline(DoorwayPipeline(), pipeline);
	}

	uint64_t AddDoorwayImage(Renderer &renderer) {
		auto &State = RendererAccess::State(renderer);
		RendererAccess::RequireOwningThread(renderer, "AddDoorwayImage");
		State->DoorwayImages.push_back({.Handle = State->NextDoorwayImage});
		return State->NextDoorwayImage++;
	}

	void DropDoorwayImage(Renderer &renderer, uint64_t handle) {
		auto &State = RendererAccess::State(renderer);
		RendererAccess::RequireOwningThread(renderer, "DropDoorwayImage");
		std::erase_if(State->DoorwayImages, [&](const auto &image) {
			if (image.Handle != handle) return false;
			gpu::ReleaseTexture(State->Device, image.Texture);
			return true;
		});
	}

	bool DoorwayImageReady(const Renderer &renderer, uint64_t handle) {
		return RendererAccess::State(renderer)->DoorwayTexture(handle) != nullptr;
	}

	SDL_GPUTexture *Renderer::Impl::DoorwayTexture(uint64_t handle) const {
		const auto image = std::ranges::find(DoorwayImages, handle, &DoorwayImage::Handle);
		return image == DoorwayImages.end() ? nullptr : image->Texture;
	}

	bool Renderer::Impl::RecordDoorwayImage(
		SDL_GPUCommandBuffer *command, uint64_t handle, const NamedTexture &source
	) {
		const auto image = std::ranges::find(DoorwayImages, handle, &DoorwayImage::Handle);
		if (image == DoorwayImages.end() || !source.IsValid()) return true;
		if (image->Width != source.Width || image->Height != source.Height ||
			image->Format != source.Format) {
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D;
			info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
			info.format = source.Format;
			info.width = source.Width;
			info.height = source.Height;
			info.layer_count_or_depth = info.num_levels = 1;
			info.sample_count = SDL_GPU_SAMPLECOUNT_1;
			SDL_GPUTexture *texture = gpu::CreateTexture(Device, &info);
			if (!texture) return false;
			gpu::ReleaseTexture(Device, image->Texture);
			*image = {handle, texture, source.Width, source.Height, source.Format};
		}
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		if (!copy) return false;
		SDL_GPUTextureLocation from{}, to{};
		from.texture = source.Texture;
		to.texture = image->Texture;
		SDL_CopyGPUTextureToTexture(copy, &from, &to, source.Width, source.Height, 1, false);
		SDL_EndGPUCopyPass(copy);
		return true;
	}
}
