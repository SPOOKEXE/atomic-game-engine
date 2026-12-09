// Editors joined over loopback transports, for the edit stream suites.
//
// One editor is a universe, a scene and a command log. `Session` wires a host
// and one guest, `Crowd` a host and two guests. Each publishes its committed
// waypoints the way `Editor::InstallHistoryWatcher` does in the real thing, and
// every byte crosses a real transport through `EncodeEdits`.

#pragma once

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/Values.hpp>
#include <engine/net/Transport.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <studio/Commands.hpp>
#include <studio/EditStream.hpp>
#include <vector>

namespace editsession {
	using engine::core::Name;
	using engine::core::Vector3;
	using engine::ecs::Entity;
	using engine::ecs::NULL_ENTITY;
	using engine::ecs::Store;
	using engine::game::PropertyValue;
	using engine::net::MakeLoopbackTransport;
	using engine::net::Transport;
	using engine::world::Universe;
	using engine::world::WorldId;
	using engine::world::WorldSettings;
	using studio::Command;
	using studio::CommandLog;
	using studio::EditStream;
	using studio::HOST_EDITOR;
	using studio::InstancePath;

	// One editor: a universe, a scene called the same thing in both, and a log.
	//
	// **The scene's name is what makes two of these the same project.** A
	// `WorldId` is an index into one process's registry, so the worlds are
	// matched by name and nothing on the wire carries a handle.
	struct Editor {
		Universe Worlds;
		WorldId Scene;
		CommandLog Log;

		explicit Editor(std::string_view scene = "Scene") : Log(Worlds) {
			WorldSettings settings;
			settings.Name = Name(std::string(scene));
			Scene = Worlds.Create(settings);
			Worlds.Enter(Scene, [](Store &store) { engine::scene::InstallServices(store); });
		}

		Editor(const Editor &) = delete;
		Editor &operator=(const Editor &) = delete;

		Entity Workspace() {
			Entity found = NULL_ENTITY;
			Worlds.Enter(Scene, [&found](Store &store) { found = engine::scene::WorkspaceOf(store); });
			return found;
		}

		Entity Insert(Entity parent, const std::string &name) {
			Entity created = NULL_ENTITY;
			Worlds.Enter(Scene, [&](Store &store) {
				created = store.CreateInstance(engine::scene::PartClass(), name);
				if (created != NULL_ENTITY && parent != NULL_ENTITY) {
					store.SetParent(created, parent);
				}
				Log.RecordCreate(store, Scene, created, "Insert " + name);
			});
			return created;
		}

		void Destroy(Entity instance, const std::string &what) {
			Worlds.Enter(Scene, [&](Store &store) {
				Log.RecordDestroy(store, Scene, instance, "Delete " + what);
				store.DestroyInstance(instance);
			});
		}

		// Writes a part's size and records it, the way the property panel does.
		void Resize(Entity instance, float size) {
			Worlds.Enter(Scene, [&](Store &store) {
				const engine::ecs::PropertyDescriptor *descriptor = nullptr;
				const engine::ecs::ClassId klass = store.ClassOf(instance);
				for (const engine::ecs::PropertyDescriptor &candidate :
					 engine::ecs::Classes::Describe(klass).Properties) {
					if (candidate.Name == Name("Size")) {
						descriptor = &candidate;
					}
				}
				REQUIRE(descriptor != nullptr);

				PropertyValue before;
				REQUIRE(engine::game::ReadProperty(store, instance, *descriptor, before));

				PropertyValue after = before;
				after.Vector3 = Vector3{size, size, size};
				REQUIRE(engine::game::WriteProperty(store, instance, *descriptor, after));

				Log.RecordProperty(Scene, instance, Name("Size"), before, after, "Resize");
			});
		}

		Entity Find(const InstancePath &path) {
			Entity found = NULL_ENTITY;
			Worlds.Enter(Scene, [&](Store &store) { found = studio::ResolvePath(store, path); });
			return found;
		}

		size_t ChildCount(Entity parent) {
			size_t count = 0;
			Worlds.Enter(Scene, [&](Store &store) {
				store.EachChild(parent, [&count](Entity) { count++; });
			});
			return count;
		}

		float SizeOf(Entity instance) {
			float size = 0.0f;
			Worlds.Enter(Scene, [&](Store &store) {
				if (const engine::scene::Bounds *bounds = store.Get<engine::scene::Bounds>(instance)) {
					// The store keeps half extents; `Size` is twice that.
					size = bounds->HalfExtent.X * 2.0f;
				}
			});
			return size;
		}
	};

	// Two editors, wired to each other over a real session.
	struct Session {
		Editor Host;
		Editor Guest;
		std::vector<std::unique_ptr<Transport>> Transports;
		std::unique_ptr<EditStream> HostStream;
		std::unique_ptr<EditStream> GuestStream;
		double Now = 0.0;

		explicit Session(bool hostV5 = false, bool guestV5 = false) {
			Transports = MakeLoopbackTransport(2);
			REQUIRE(Transports.size() == 2);

			HostStream = EditStream::Host(*Transports[0], Host.Log, Host.Worlds, 0, nullptr, hostV5);
			GuestStream = EditStream::Join(
				*Transports[1], Transports[0]->Local(), Now, Guest.Log, Guest.Worlds, nullptr, guestV5
			);

			// Each editor publishes its own committed waypoints, which is the
			// wiring `Editor::InstallHistoryWatcher` does in the real thing.
			CommandLog::Watcher hosting;
			hosting.Committed = [this](uint64_t waypoint, std::span<const Command> group) {
				HostStream->Publish(waypoint, group, Now);
			};
			Host.Log.Watch(hosting);

			CommandLog::Watcher guesting;
			guesting.Committed = [this](uint64_t waypoint, std::span<const Command> group) {
				GuestStream->Publish(waypoint, group, Now);
			};
			Guest.Log.Watch(guesting);
		}

		void Tick() {
			Now += 1.0 / 60.0;
			GuestStream->Pump(Now);
			HostStream->Pump(Now);
			GuestStream->Pump(Now);
		}

		// **Several ticks, not one.** A reliable message is queued by the send
		// and put on the wire by the advance at the end of the tick, so the
		// earliest the far end can see it is the next one.
		void Settle(int ticks = 8) {
			for (int step = 0; step < ticks; ++step) {
				Tick();
			}
		}

		bool Connect() {
			// **Both ends, because they do not finish on the same tick.** A TLS
			// client is done when it has verified the server's Finished and the
			// server is done when the client's arrives, which is one flight
			// later - so a harness that returned on the guest's answer would
			// have the host publish into a session that cannot carry yet.
			const auto ready = [this] { return GuestStream->Connected() && HostStream->Editors() == 2; };
			for (int step = 0; step < 256 && !ready(); ++step) {
				Tick();
			}
			return ready();
		}
	};

	struct Fixture {
		Fixture() {
			engine::parallel::Jobs::Start(1);
			engine::scene::RegisterSceneComponents();
			engine::scene::RegisterSceneClasses();
		}
		~Fixture() {
			engine::parallel::Jobs::Stop();
		}
		Fixture(const Fixture &) = delete;
		Fixture &operator=(const Fixture &) = delete;
	};

	// A host and two guests, all three sharing one document.
	struct Crowd {
		Editor Host;
		Editor First;
		Editor Second;
		std::vector<std::unique_ptr<Transport>> Transports;
		std::unique_ptr<EditStream> HostStream;
		std::unique_ptr<EditStream> FirstStream;
		std::unique_ptr<EditStream> SecondStream;
		double Now = 0.0;

		Crowd() {
			Transports = MakeLoopbackTransport(3);
			REQUIRE(Transports.size() == 3);

			HostStream = EditStream::Host(*Transports[0], Host.Log, Host.Worlds);
			FirstStream =
				EditStream::Join(*Transports[1], Transports[0]->Local(), Now, First.Log, First.Worlds);
			SecondStream =
				EditStream::Join(*Transports[2], Transports[0]->Local(), Now, Second.Log, Second.Worlds);

			Wire(Host.Log, *HostStream);
			Wire(First.Log, *FirstStream);
			Wire(Second.Log, *SecondStream);
		}

		void Wire(CommandLog &log, EditStream &stream) {
			CommandLog::Watcher watcher;
			watcher.Committed = [this, &stream](uint64_t waypoint, std::span<const Command> group) {
				stream.Publish(waypoint, group, Now);
			};
			log.Watch(watcher);
		}

		void Tick() {
			Now += 1.0 / 60.0;
			FirstStream->Pump(Now);
			SecondStream->Pump(Now);
			HostStream->Pump(Now);
			FirstStream->Pump(Now);
			SecondStream->Pump(Now);
		}

		void Settle(int ticks = 12) {
			for (int step = 0; step < ticks; ++step) {
				Tick();
			}
		}

		bool Connect() {
			for (int step = 0; step < 256; ++step) {
				Tick();
				if (FirstStream->Connected() && SecondStream->Connected() &&
					FirstStream->Self() != HOST_EDITOR && SecondStream->Self() != HOST_EDITOR) {
					return true;
				}
			}
			return false;
		}
	};
}
