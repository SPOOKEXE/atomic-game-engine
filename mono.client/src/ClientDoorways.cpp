// What a flat doorway to another world shows: that world, drawn here from the
// copy this client holds of it. The world on screen is one such copy, so a door
// in the far world that leads back shows it too.

#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/portals/Wormhole.hpp>

#include <algorithm>
#include <array>
#include <client/Client.hpp>
#include <client/Scene.hpp>

namespace client {
	namespace {
		// The most worlds doorways are followed through in one frame.
		constexpr size_t MAX_DOORWAY_WORLDS = 8;

		struct DoorwayRoom {
			engine::world::WorldId World;
			std::array<engine::scene::WormholeState, engine::scene::MAX_SCENE_WORMHOLES> Pairs;
			bool Collected = false;
			bool Ready = false;
		};
	}

	void Client::DrawDoorways(
		engine::render::View &view, engine::world::WorldId eyeWorld, uint32_t width, uint32_t height
	) {
		using namespace engine;
		view.DoorwayPictures = {};
		if (!eyeWorld.IsValid() || width == 0 || height == 0) return;
		ENGINE_PROFILE_CAT("client doorways", core::ProfileCategory::Portals);

		// The eye's world, then every world held here that a doorway in one
		// already found leads to.
		static thread_local std::vector<WorldIdentity> known;
		known.clear();
		std::vector<DoorwayRoom> rooms;
		std::vector<render::DoorwayWorld> worlds;
		rooms.reserve(MAX_DOORWAY_WORLDS);
		worlds.reserve(MAX_DOORWAY_WORLDS);
		const auto open = [&](core::Name name, world::WorldId world) {
			DoorwayRoom &room = rooms.emplace_back();
			room.World = world;
			size_t count = 0;
			Universe_->Enter(world, [&](ecs::Store &store) {
				if (!name.IsValid()) {
					const auto *replica = store.Resource<world::Replica>();
					name = replica && replica->Active && replica->Of.IsValid() ? replica->Of
																			   : Universe_->NameOf(world);
				}
				count = scene::ResolveWormholes(store, room.Pairs);
			});
			const auto copy =
				std::ranges::find_if(PortalCopies, [&](const auto &held) { return held->World == world; });
			const float reach = copy == PortalCopies.end() ? 0.0f : (*copy)->Reach;
			worlds.push_back({name, std::span(room.Pairs).first(count), reach});
		};
		open({}, eyeWorld);
		for (size_t index = 0; index < rooms.size(); ++index) {
			for (const scene::WormholeState &pair : worlds[index].Pairs) {
				if (!pair.RemoteWorld.IsValid() || !render::TakesDoorwayPicture(pair)) continue;
				if (rooms.size() == MAX_DOORWAY_WORLDS ||
					std::ranges::find(worlds, pair.RemoteWorld, &render::DoorwayWorld::Name) != worlds.end())
					continue;
				if (known.empty()) SurveyWorlds(*Universe_, known);
				const auto far = ResolveDestinationWorld(known, eyeWorld, pair.RemoteWorld);
				if (far.IsValid() && !Universe_->IsRemote(far)) open(pair.RemoteWorld, far);
			}
		}

		render::DoorwayFrame frame;
		frame.Worlds = worlds;
		frame.Camera = view.CameraFrame;
		frame.Lens = view.Camera;
		frame.Projection =
			view.Projection
				? *view.Projection
				: scene::ResolveCamera(view.CameraFrame, view.Camera, float(width) / float(height))
					  .Projection;
		frame.Width = width;
		frame.Height = height;
		frame.EyeSlot = view.Slot;

		std::optional<render::WorldViewInterface> spatial;
		const auto bind = [&](size_t index, render::View &picture) -> render::DoorwayPictures::Bound {
			DoorwayRoom &room = rooms[index];
			auto &packet = DoorwayPackets[room.World.Index];
			if (!packet) packet = std::make_unique<PortalWorldView>();
			const bool first = !room.Collected;
			if (first) {
				room.Collected = true;
				// The worlds on screen and the local ones were presented before
				// their rows were collected.
				if (room.World != Replicated && std::ranges::count(Simulated, room.World) == 0 &&
					std::ranges::count(PortalPresented, room.World) == 0) {
					if (Universe_->Present(
							room.World, ParticleDeltaSeconds, Universe_->AlphaOf(room.World)
						) != world::WorldStatus::Ok)
						return {};
					PortalPresented.push_back(room.World);
				}
				room.Ready = CollectPortalWorld(*packet, room.World);
			}
			if (!room.Ready) return {};
			const core::Vector2 extent{float(picture.Target->Width), float(picture.Target->Height)};
			Universe_->Enter(room.World, [&](ecs::Store &store) {
				render::CollectWorldCamera(store, picture, extent, packet->Camera);
				render::CollectSurfaceViews(store, packet->Surfaces, &picture, packet->Frame.Slots);
			});
			if (!render::BindWorldView(
					packet->Frame,
					packet->Camera,
					{.World = room.World.Index,
					 .Name = Universe_->NameOf(room.World),
					 .Identity = packet->Frame.Identity,
					 .ContentOwner = packet->Frame.Name,
					 .ForeignContentOwners = ContentBindings,
					 .Pipeline = {}},
					picture
				))
				return {};
			if (!Settings.EnableParticles) picture.Particles = {};
			// A world's particles step once a frame, in the first view of it.
			picture.ParticleDelta = first && index != 0 ? ParticleDeltaSeconds : 0.0f;
			picture.Surfaces = packet->Surfaces;
			packet->Interface.SetContentOwner(packet->Frame.Name);
			packet->Interface.Submit(packet->Camera, extent, extent);
			spatial.emplace(&packet->Interface, nullptr);
			return {true, &*spatial, packet->Frame.Seconds, packet->Camera.Compiled.Signature()};
		};
		(void)DoorwayImages.Draw(Renderer, frame, bind);
		view.DoorwayPictures = DoorwayImages.In(worlds.front().Name);
	}
}
