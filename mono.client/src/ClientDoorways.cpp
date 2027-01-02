// What a flat doorway to another world shows: that world, drawn here from the
// copy this client holds of it. The world on screen is one such copy, so a door
// in the far world that leads back shows it too.

#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/render/portal/PortalDraws.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/CameraContinuation.hpp>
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
			// This world's rows with its guests added, when it has any.
			std::vector<engine::scene::DrawInstance> Rows;
			std::vector<engine::core::CFrame> Joints;
		};

		// A body past the middle of a doorway to another world. Its rows stand in
		// that world's coordinates and are still this world's to draw, until the far
		// server hands its own copy over.
		struct Guest {
			// What its rows call their rig.
			uint64_t Root = 0;
			// The doorway, in the pairs it was found among.
			uint32_t Pair = 0;

			bool Owns(const engine::scene::DrawInstance &row) const {
				return row.Variant == 0 && row.Surface < 0 && (row.Rig == Root || row.Source == Root);
			}
		};

		// @param eyeRig The body a first person looks out of, which nobody sees.
		void GuestsOf(
			const engine::ecs::Store &store,
			std::span<const engine::scene::WormholeState> pairs,
			uint64_t eyeRig,
			std::vector<Guest> &guests
		) {
			using namespace engine;
			guests.clear();
			std::array<scene::WormholeRiderState, scene::MAX_SCENE_WORMHOLE_RIDERS> riders;
			scene::WormholeEyeState eye;
			const size_t count = scene::ResolveWormholeRiders(store, pairs, riders, eye);
			const auto *held = store.Resource<scene::CameraCharacterHold>();
			for (const scene::WormholeRiderState &rider : std::span(riders).first(count)) {
				const uint8_t side = rider.Position[3] < 0.0f ? 0 : 1;
				if (pairs[rider.Pair].RemoteSide != side || !render::TakesDoorwayPicture(pairs[rider.Pair]))
					continue;
				// A held body's rows keep the root the near server has taken away.
				const bool isHeld = held != nullptr && held->Active && held->Root.Id == rider.Entity;
				const uint64_t root = isHeld ? held->SourceRoot.Id : rider.Entity;
				if (root != eyeRig) guests.push_back({root, rider.Pair});
			}
		}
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
		constexpr auto DOORWAY = graph::RecursionSource::Doorway;
		frame.Recursion = Renderer.RecursionOf(view.Pipeline)[static_cast<size_t>(DOORWAY)];
		frame.Pipeline = Renderer.InnerPipeline(view.Pipeline, DOORWAY);

		static thread_local std::vector<Guest> guests;
		static thread_local std::vector<scene::DrawInstance> bodies;
		static thread_local std::vector<std::byte> carried;
		Universe_->Enter(eyeWorld, [&](ecs::Store &store) {
			GuestsOf(store, worlds.front().Pairs, view.EyeRig, guests);
		});
		// Adds the bodies on their way from the eye's world into a picture of theirs.
		const auto welcome = [&](DoorwayRoom &room, core::Name far, const render::View &home) {
			bodies.clear();
			for (const Guest &guest : guests)
				if (worlds.front().Pairs[guest.Pair].RemoteWorld == far)
					std::ranges::copy_if(view.Instances, std::back_inserter(bodies), [&](const auto &row) {
						return guest.Owns(row);
					});
			if (bodies.empty()) return;
			std::string error;
			bool ready = false;
			Universe_->Enter(eyeWorld, [&](ecs::Store &store) {
				ready = render::EncodePortalDraws(store, bodies, view.JointFrames, carried, error);
			});
			if (!ready) return;
			room.Rows.assign(home.Instances.begin(), home.Instances.end());
			room.Joints.assign(home.JointFrames.begin(), home.JointFrames.end());
			Universe_->Enter(room.World, [&](ecs::Store &store) {
				ready = render::AppendPortalDraws(
					carried, Universe_->NameOf(eyeWorld), room.Rows, room.Joints, error, nullptr, &store
				);
			});
			if (!ready) room.Rows.clear();
		};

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
				if (!PresentedThisFrame(room.World)) {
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
				render::CollectWorldCamera(
					store, picture, extent, packet->Camera, false, packet->Interface.FontPackageForCompile()
				);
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
			if (first && index != 0) welcome(room, worlds[index].Name, picture);
			if (!room.Rows.empty()) {
				picture.Instances = room.Rows;
				picture.JointFrames = room.Joints;
			}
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

		// The part of a guest still on this side shows in this view, behind which
		// the doorway's picture has the rest.
		if (guests.empty()) return;
		GuestRows.assign(view.Instances.begin(), view.Instances.end());
		for (const Guest &guest : guests) {
			const scene::WormholeState &pair = worlds.front().Pairs[guest.Pair];
			const core::CFrame back = pair.RemoteSide == 0 ? pair.FrameB * pair.FrameA.Inverse()
														   : pair.FrameA * pair.FrameB.Inverse();
			for (scene::DrawInstance &row : GuestRows)
				if (guest.Owns(row)) row.Frame = back * row.Frame;
		}
		view.Instances = GuestRows;
		view.InstanceRevision = 0;
	}
}
