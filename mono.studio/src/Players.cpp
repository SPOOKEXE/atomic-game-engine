// Players in the editor's own process, and the viewport you drive one from.
//
// **The studio hosts both halves natively - there is no second program.**
// `PlayLink` has held an `Authority` over the world being played and a `Replica`
// of it in a second world since v0.7, which is a whole client short of a client:
// the replica received state and nobody was in it. This file is the missing
// half. A link now admits a `Player`, gives it a blocky character, and tells the
// replica which player it is; a viewport pinned to that replica looks through
// the camera behind that character and feeds it the keyboard.
//
// **Run and Play stop being two features and become a count.** `RunMode::Server`
// is a run with no clients and `RunMode::Play` is a run with one; Spawn Player
// adds one to either, so a Run becomes a Play by pressing a button, and a Play
// becomes the two-client arrangement that is the only way to see one client
// disagree with another.
//
// What is deliberately *not* here: any second way to stand a client up.
// `BeginRun` calls `SpawnPlayer` for the clients Play asks for, so there is one
// path that admits somebody and one place that can be wrong about it.

#include "EditorState.hpp"
#include "PlayedInput.hpp"

#include <engine/core/Clock.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/TeleportFollow.hpp>
#include <engine/gui/Services.hpp>
#include <engine/inputactions/World.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/script/PlayerGui.hpp>
#include <engine/world/Universe.hpp>

#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <client/Scene.hpp>
#include <imgui.h>
#include <string>
#include <studio/Editor.hpp>
#include <studio/PlayLink.hpp>

namespace studio {

	namespace {
		using engine::ecs::Entity;
		using engine::ecs::NULL_ENTITY;
		using engine::ecs::Store;
		using engine::scene::InputState;
		using engine::scene::KeyCode;
		using engine::scene::MouseButton;

		// How long a client may be in no world at all before it is given up on.
		//
		// **A second at sixty frames, against a window that is two ticks wide.**
		// The generous figure is for the case the tight one gets wrong: a paused
		// destination world does not pump its inbox, so an author who paused the
		// far side while somebody was crossing would watch the client be
		// destroyed for it.
		constexpr int LOST_FRAMES = 60;

		// Whether this world is somebody's to play. A character is not asked for:
		// a game with `CharacterAutoLoads` off, such as one that is a car, reads
		// its keys in its own scripts.
		bool HasPlayer(Store &store) {
			const auto *local = store.Resource<engine::scene::LocalPlayer>();
			return local != nullptr && store.Alive(local->Instance);
		}
	}

	bool
	Editor::DrivePlayer(WorldId world, bool pointer, bool active, bool selected, DeviceEmulation *device) {
		if (!world.IsValid() || !IsReplicaWorld(world)) {
			return false;
		}
		using engine::scene::DeviceInput;

		ImGuiIO &io = ImGui::GetIO();

		// **`WantTextInput` and not `WantCaptureKeyboard`**, which is the same
		// correction `DriveCameraFor` carries at length: hovering an imgui
		// window raises the capture flags, so a guard on those is a guard that
		// is true exactly when the viewport is the thing being used. Typing in
		// the script editor must not walk a character; clicking the picture must
		// not stop it.
		const bool driving = selected && !io.WantTextInput;
		const bool ownsPointer = driving && (pointer || active);

		// What the emulated device lets through. The panel preset lets
		// everything through, so an unemulated panel plays as it always has.
		const bool emulating = device != nullptr && device->Active();
		const bool keyboard = !emulating || device->Offers(DeviceInput::Keyboard);
		const bool mouse = !emulating || device->Offers(DeviceInput::Mouse);
		const bool pad = emulating && device->Offers(DeviceInput::Gamepad);
		const bool headset = emulating && device->Offers(DeviceInput::Headset);
		const bool touch = emulating && device->Offers(DeviceInput::Touch);

		// A headset's head and hands move before the frame is written, so the
		// pose a script reads is this frame's.
		if (headset && ownsPointer) {
			HeadsetTarget target = HeadsetTarget::None;
			if (io.KeyCtrl && io.KeyShift && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
				target = HeadsetTarget::LeftHand;
			} else if (io.KeyCtrl && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
				target = HeadsetTarget::RightHand;
			} else if (ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
				target = HeadsetTarget::Head;
			}
			const float wheel = target == HeadsetTarget::Head ? 0.0f : io.MouseWheel;
			StepHeadsetRig(device->Headset, target, glm::vec2{io.MouseDelta.x, io.MouseDelta.y}, wheel);
		}

		// Right drag on a pad-only device is the right stick, at full tilt
		// for a quick flick of the mouse.
		constexpr float LOOK_PER_PIXEL = 0.08f;
		glm::vec2 look{0.0f};
		if (pad && !mouse && !headset && ownsPointer && ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
			look = glm::clamp(
				glm::vec2{io.MouseDelta.x, io.MouseDelta.y} * LOOK_PER_PIXEL,
				glm::vec2{-1.0f},
				glm::vec2{1.0f}
			);
		}

		bool drove = false;
		bool touched = false;

		Universe->Enter(world, [&](Store &store) {
			// The device is the world's whether or not anybody is in it yet: a
			// control script picks its scheme on start, before the body arrives.
			if (device != nullptr) {
				if (emulating) {
					store.SetResource(DeviceProfileFor(*device));
				} else if (store.HasResource<engine::scene::DeviceProfile>()) {
					store.RemoveResource<engine::scene::DeviceProfile>();
				}
				if (headset) {
					if (!store.HasResource<engine::scene::HeadsetState>()) {
						engine::scene::HeadsetState fresh;
						fresh.RecenterRequests = device->SeenRecenter;
						store.SetResource(fresh);
					}
					auto *tracked = store.ResourceMutable<engine::scene::HeadsetState>();
					// `VRService:RecenterUserHeadCFrame()` makes where the head
					// is looking the new forward.
					if (tracked->RecenterRequests != device->SeenRecenter) {
						device->SeenRecenter = tracked->RecenterRequests;
						device->Headset.Yaw = 0.0f;
						device->Headset.Pitch = 0.0f;
					}
					WriteHeadset(device->Headset, *tracked);
				} else if (store.HasResource<engine::scene::HeadsetState>()) {
					store.RemoveResource<engine::scene::HeadsetState>();
				}

				// A touch device's fingers are the translator's, which
				// `EmulateTouch` fed this frame. Only what happened while this panel
				// was played is its world's, and a panel played no more hears the
				// lifts of the fingers it held.
				if (touch) {
					engine::scene::TouchState fingers;
					if (const auto *had = store.Resource<engine::scene::TouchState>()) fingers = *had;
					const engine::scene::TouchState &heard = PlayedInput->Translator.Touches();
					if (driving || fingers.Active > 0) {
						for (uint64_t at = std::max(device->TouchesSeen, heard.Oldest()); at < heard.Written;
							 at++) {
							fingers.Push(heard.At(at));
							touched = true;
						}
					}
					device->TouchesSeen = heard.Written;
					fingers.Active = driving ? heard.Active : 0;
					fingers.Enabled = true;
					store.SetResource(fingers);
				} else if (auto *fingers = store.ResourceMutable<engine::scene::TouchState>();
						   fingers != nullptr && fingers->Enabled) {
					// The replica keeps its touch row; a device without touch
					// leaves it as a desktop's, with no screen and no fingers.
					*fingers = engine::scene::TouchState{};
				}
			}

			auto *input = store.ResourceMutable<InputState>();
			if (input == nullptr || !HasPlayer(store)) {
				return;
			}

			// **Last frame's keys before this frame's**, because the difference
			// between the two *is* `WasKeyPressed`, and the jump is an edge.
			// Copying after would make every frame look like the first.
			input->Previous = input->Down;
			input->PreviousButtons = input->Buttons;

			// Rolled with the two above because it is read the same way - the
			// device change is an edge, and `input::Translator::BeginFrame` rolls
			// it there for this reason. This panel is that translator for a played
			// world.
			input->PreviousLastSource = input->LastSource;

			// Focus is an edge too (`WindowFocused`, `WindowFocusReleased`).
			// Without this roll an unselected panel reports a release every
			// frame and selecting it never reports a gain, which leaves the
			// default `ControlModule` stopped.
			input->PreviousFocused = input->Focused;

			input->Down = {};
			input->Buttons = 0;
			input->MouseDelta = {};
			input->WheelDelta = 0.0f;

			// **`Focused` means "this panel has the input", not "the window
			// does".** A studio with two client views must have at most one of
			// them walking, and the selected panel is the one somebody means -
			// the default `ControlModule` hears `WindowFocusReleased` and stops
			// the character dead, which is exactly the wanted behaviour for the
			// other panel.
			input->Focused = driving;

			if (!driving) {
				if (device != nullptr) {
					device->Pad = {};
				}
				input->Pressed = {};
				input->Typing = {};
				input->PressedButtons = 0;
				if (auto *controllers = store.ResourceMutable<engine::scene::ControllerState>();
					controllers != nullptr) {
					*controllers = {};
				}
				return;
			}

			// Every key the window's translator holds, as the client copies them,
			// so a script's `InputBegan` hears any key and not only the ones a
			// character controller reads.
			const engine::scene::InputState &translated = PlayedInput->Translator.State();
			input->Down = translated.Down;
			// A script's keys are pressed beside the person's.
			const engine::scene::InputState &scripted = PlayedInput->Scripted.State();
			const bool automated = world == PlayedInput->AutomatedWorld;
			for (size_t word = 0; automated && word < std::size(input->Down.Words); word++)
				input->Down.Words[word] |= scripted.Down.Words[word];
			// A key pressed and released within this frame is held for it, so
			// a quick tap still reaches the world once.
			engine::inputactions::HardwareInput hardware;
			const auto press = [&](const engine::input::Translator &from) {
				for (const KeyCode key : from.PendingPresentation().KeyPresses) {
					if (input->Down.Has(key)) continue;
					hardware.Tapped.Set(key, true);
					input->Down.Set(key, true);
				}
			};
			press(PlayedInput->Translator);
			if (automated) press(PlayedInput->Scripted);
			// While a TextBox has the keyboard, keys are typing: nobody moves,
			// and `InputBegan` reports them as taken, as in the client.
			if (engine::gui::FocusedTextBox(store) != engine::ecs::NULL_ENTITY)
				input->TypeKeys(input->Typing, translated.Previous);
			else
				input->Typing = {};

			// The keys as typed, before a device without a keyboard hides them:
			// an emulated pad reads them.
			InputState typed;
			typed.Down = input->Down;
			if (!keyboard) input->Down = {};
			if (input->Down.Any()) input->LastSource = engine::scene::InputSource::Keyboard;

			// The first finger is the pointer scripts read, as in the client.
			if (touched) {
				input->LastSource = engine::scene::InputSource::Touch;
				input->MousePosition = translated.MousePosition;
			}

			// All pointer motion is forwarded, as in the client: whether it turns
			// the camera is the camera script's rule, and `InputChanged` hears
			// it either way.
			if (mouse && ownsPointer) {
				input->MouseDelta = {io.MouseDelta.x, io.MouseDelta.y};
				if (input->MouseDelta.X != 0.0f || input->MouseDelta.Y != 0.0f)
					input->LastSource = engine::scene::InputSource::MouseMovement;
			}
			const auto forward =
				[&](ImGuiMouseButton held, MouseButton button, engine::scene::InputSource source) {
					if (!mouse || !ownsPointer || !ImGui::IsMouseDown(held)) return;
					input->Buttons |= static_cast<uint8_t>(1u << static_cast<uint8_t>(button));
					input->LastSource = source;
				};
			forward(ImGuiMouseButton_Middle, MouseButton::Middle, engine::scene::InputSource::MouseButton3);
			forward(ImGuiMouseButton_Right, MouseButton::Right, engine::scene::InputSource::MouseButton2);
			forward(ImGuiMouseButton_Left, MouseButton::Left, engine::scene::InputSource::MouseButton1);

			input->WheelDelta = mouse && ownsPointer ? io.MouseWheel : 0.0f;
			if (automated && mouse) {
				input->Buttons |= scripted.Buttons;
				input->MouseDelta = input->MouseDelta + scripted.MouseDelta;
				input->WheelDelta += scripted.WheelDelta;
				if (scripted.LastSource != engine::scene::InputSource::Keyboard &&
					(scripted.Buttons != 0 || scripted.MouseDelta != engine::core::Vector2{}))
					input->LastSource = scripted.LastSource;
			}
			if (input->WheelDelta != 0.0f) {
				input->LastSource = engine::scene::InputSource::MouseWheel;
			}

			// **The press edges, kept for the tick that will read them.**
			// `PlayLink::Step` runs once per tick and frames outnumber ticks, so
			// a space bar tapped between two ticks lands on a frame no tick ever
			// looks at. This used to be answered here, by reaching past
			// `InputState` for imgui's own edge and calling `PlayLink::Jump` on
			// the link that happened to own this world - a second input path
			// that only jump travelled, wired by hand to one key.
			//
			// `InputState::Pressed` is that latch in the one place both hosts
			// share, so jump is an ordinary key: it goes into `Down` with W, A,
			// S and D above and the control script reads them together.
			input->LatchPresses();

			if (auto *controllers = store.ResourceMutable<engine::scene::ControllerState>();
				controllers != nullptr) {
				uint32_t latched[engine::scene::MAX_CONTROLLERS] = {};
				for (size_t index = 0; index < engine::scene::MAX_CONTROLLERS; index++) {
					latched[index] = controllers->Slots[index].PressedButtons;
				}
				*controllers = PlayedInput->Translator.Controllers();
				if (controllers->HasFrameEvents()) {
					input->LastSource = PlayedInput->Translator.State().LastSource;
				}

				const auto firstFree = [&] {
					size_t free = 0;
					while (free < engine::scene::MAX_CONTROLLERS && controllers->Slots[free].Connected)
						free++;
					return free;
				};
				const engine::scene::ControllerState &scriptedPads = PlayedInput->Scripted.Controllers();
				if (automated && scriptedPads.Slots[0].Connected) {
					if (const size_t at = firstFree(); at < engine::scene::MAX_CONTROLLERS) {
						controllers->Slots[at] = scriptedPads.Slots[0];
						if (scriptedPads.HasFrameEvents())
							input->LastSource = static_cast<engine::scene::InputSource>(
								static_cast<uint8_t>(engine::scene::InputSource::Gamepad1) + at
							);
					}
				}

				// A device with a pad gets the keyboard's in the first slot no
				// real pad holds, so a pad that is plugged in but idle does not
				// take the keyboard away, and plugging one in mid-play just works.
				const size_t free = firstFree();
				if (pad && free < engine::scene::MAX_CONTROLLERS) {
					EmulateGamepad(typed, look, device->Pad);
					controllers->Slots[free] = device->Pad;
					const engine::scene::ControllerSlot &emulated = device->Pad;
					bool changed = emulated.Connected != emulated.PreviousConnected ||
								   emulated.Buttons != emulated.PreviousButtons;
					for (size_t axis = 0; axis < static_cast<size_t>(engine::scene::ControllerAxis::Count);
						 axis++)
						changed = changed || emulated.Axes[axis] != emulated.PreviousAxes[axis];
					if (changed) {
						input->LastSource = static_cast<engine::scene::InputSource>(
							static_cast<uint8_t>(engine::scene::InputSource::Gamepad1) + free
						);
					}
				}
				for (size_t index = 0; index < engine::scene::MAX_CONTROLLERS; index++) {
					controllers->Slots[index].PressedButtons |= latched[index];
				}
				controllers->LatchPresses();
			}
			hardware.Sources[0].Devices = &PlayedInput->Translator.Devices().Devices();
			hardware.Sources[0].Events = PlayedInput->Translator.Devices().Events();
			hardware.Keyboard = keyboard;
			hardware.Pointer = mouse && ownsPointer;
			if (automated) {
				hardware.Sources[1].Devices = &PlayedInput->Scripted.Devices().Devices();
				hardware.Sources[1].Events = PlayedInput->Scripted.Devices().Events();
				// The script's pointer is this panel's wherever the person's is, and then
				// the person's clicks on another panel are not for this world.
				if (mouse && !ownsPointer) {
					hardware.Pointer = true;
					hardware.Sources[0].Events = PlayedInput->EventsWithoutPointer();
				}
			}
			hardware.Nanoseconds = SDL_GetTicksNS();
			engine::inputactions::FeedInputActions(store, hardware);
			if (auto *actions = engine::inputactions::ActionsOf(store);
				actions != nullptr && State->InputProfiles != nullptr)
				State->InputProfiles->Follow(store.Identity(), *actions, engine::core::Clock::Seconds());
			drove = true;
		});

		return drove;
	}

	void Editor::DriveRumble() {
		// The panel being played. Every other world lost its focus, which ended its
		// effects.
		const size_t panel = PlayedInput->FingerViewport;
		const WorldId world = panel <= Extras.size() ? ViewportWorld(panel) : WorldId{};
		engine::inputactions::RumbleOrder order;
		if (world.IsValid()) {
			Universe->Enter(world, [&](engine::ecs::Store &store) {
				if (const auto *actions = engine::inputactions::ActionsOf(std::as_const(store));
					actions != nullptr)
					order = actions->Rumble();
			});
		}
		PlayedInput->Rumble.Drive(PlayedInput->Translator.Devices(), order, SDL_GetTicksNS());
	}

	void Editor::ReleaseViewportInput() {
		for (WorldRun &run : Runs) {
			for (const std::unique_ptr<PlayLink> &link : run.Links) {
				if (link != nullptr) {
					(void)DrivePlayer(link->ReplicaWorld(), false, false, false);
				}
			}
		}
	}

	Editor::WorldRun *Editor::RunOwning(WorldId world) {
		if (!world.IsValid()) {
			return nullptr;
		}

		if (WorldRun *direct = RunOf(world); direct != nullptr) {
			return direct;
		}

		// A replica names no run of its own - it *is* part of one. Found by
		// asking each run's links rather than by keeping a second map, which
		// would be a copy of the same fact and would go stale on Stop.
		for (WorldRun &run : Runs) {
			for (const std::unique_ptr<PlayLink> &link : run.Links) {
				if (link != nullptr && link->ReplicaWorld() == world) {
					return &run;
				}
			}
		}

		return nullptr;
	}

	bool Editor::SpawnPlayer(WorldId world) {
		WorldRun *run = RunOwning(world);
		if (run == nullptr) {
			Say("nothing is running here - press Play or Run first", engine::core::LogLevel::Warning);
			return false;
		}
		ENGINE_PROFILE_CAT("spawn player", engine::core::ProfileCategory::Simulation);

		auto link = std::make_unique<PlayLink>();
		link->SetBreakpoints(&Breakpoints);
		link->SetScriptProfiling(ShowScriptProfile);
		link->SetComputeHost([this](std::string worldName) {
			return Renderer.ComputeForWorld(std::move(worldName));
		});
		link->SetNodeGraphHost(client::PipelineGraphHost(RenderingProfiles));

		// Numbered by how many there already are, so the world's name stays the
		// identity it has to be - rule 4. Two clients that took one name would
		// be two worlds nothing could tell apart, in a panel or in a recording.
		const std::string label = "client " + std::to_string(run->Links.size() + 1);
		link->SetNetwork(Settings.Network);

		std::string error;
		bool linked = false;
		{
			ENGINE_PROFILE_CAT("make client world", engine::core::ProfileCategory::Simulation);
			linked = link->Start(*Universe, run->World, Settings.TickRate, error, label);
		}
		if (!linked) {
			Say("no client view: " + error, engine::core::LogLevel::Error);
			return false;
		}

		const WorldId replica = link->ReplicaWorld();
		{
			ENGINE_PROFILE_CAT("client content facts", engine::core::ProfileCategory::Assets);
			Universe->Enter(replica, [this](engine::ecs::Store &store) { ApplyKnownContentFacts(store); });
		}
		HandSourceRoot(run->World, replica);

		// **One generated split for all clients.** The first opens beside the panel
		// whose transport started Play. Later ones are tabs of the panel that shows a
		// client already, this run's first: a split each halves the last client's
		// panel, and the fourth is a strip nobody can read.
		size_t from = FocusedViewport;
		bool joinsClient = false;
		const auto shows = [this](size_t index, const WorldRun &candidate) {
			return Extras[index].Open &&
				   std::any_of(candidate.Links.begin(), candidate.Links.end(), [&](const auto &other) {
					   return other != nullptr && other->ReplicaWorld() == Extras[index].World;
				   });
		};
		const auto findIn = [&](const WorldRun &candidate) {
			for (size_t index = 0; index < Extras.size() && !joinsClient; index++) {
				if (!shows(index, candidate)) continue;
				from = index + 1;
				joinsClient = true;
			}
		};
		findIn(*run);
		for (const WorldRun &other : Runs)
			findIn(other);

		const size_t made = AddViewportBeside(from);
		ViewportState *view = ExtraAt(made);
		if (view == nullptr) {
			StopPlayLink(*link);
			Say("no client view: could not allocate a viewport", engine::core::LogLevel::Error);
			return false;
		}

		view->World = replica;
		// A client is played on the device its run was started from.
		if (const DeviceEmulation &device = PanelPreview(from).Device; device.Active())
			view->GuiPreview.Device.Follow(device);
		view->CameraMemory.Place(replica, ViewportCameraPose{view->Frame, view->Yaw, view->Pitch});
		view->Flatness = {};
		view->FirstPictureWaits = true;
		view->SplitBeside = joinsClient ? 0 : from + 1;
		view->TabBeside = joinsClient ? from + 1 : 0;
		view->DockInto = 0;

		// **The run's recorded mode follows the count.** Play and Server start
		// the authority with the same server-only role, so a Server run with a
		// client added is a Play run.
		if (run->Mode == RunMode::Server) run->Mode = RunMode::Play;

		run->Links.push_back(std::move(link));
		StartPlaytestPlugins(replica, PluginRunTarget::PlaytestClient);
		Say(label + " joined");
		SyncWorldStates();
		return true;
	}

	void Editor::SimulateNetwork(const engine::net::NetworkProfile &profile) {
		Settings.Network.Profile = profile;
		for (WorldRun &run : Runs)
			for (const std::unique_ptr<PlayLink> &link : run.Links)
				if (link != nullptr) link->SetNetwork(Settings.Network);
	}

	void Editor::InterruptNetwork(double seconds) {
		for (WorldRun &run : Runs)
			for (const std::unique_ptr<PlayLink> &link : run.Links)
				if (link != nullptr) link->InterruptNetwork(seconds);
	}

	const PlayLink *Editor::InspectedLink() {
		const WorldId shown = ViewportWorld(FocusedViewport);
		const PlayLink *first = nullptr;
		for (const WorldRun &run : Runs)
			for (const std::unique_ptr<PlayLink> &link : run.Links) {
				if (link == nullptr) continue;
				if (link->ReplicaWorld() == shown) return link.get();
				if (first == nullptr) first = link.get();
			}
		return first;
	}

	bool Editor::RemovePlayer(WorldId world) {
		WorldRun *run = RunOwning(world);
		if (run == nullptr || run->Links.empty()) {
			Say("there is no client here to remove", engine::core::LogLevel::Warning);
			return false;
		}

		// **The one being looked at, when one is.** Pressing this while looking
		// at a client view means "not this one"; while looking at the server's
		// view it means "one fewer", and the last to arrive is the one that
		// goes - which is the order somebody expects from a button that adds to
		// the end.
		auto chosen = run->Links.end();
		const bool blocked = WorldLifecycleBlocked();
		const auto reserved = [&](const PlayLink &link) {
			if (ActiveClientRemoval != 0 && ActiveClientRemoval == link.ReplicaIdentity()) return true;
			const auto matches = [&](const PendingRunAction &action) {
				return action.Client == PendingClientAction::Remove && action.World == link.ReplicaWorld() &&
					   action.ClientIdentity == link.ReplicaIdentity();
			};
			return std::any_of(PendingRuns.begin(), PendingRuns.end(), matches) ||
				   std::any_of(ReadyRuns.begin(), ReadyRuns.end(), matches);
		};
		for (auto at = run->Links.begin(); at != run->Links.end(); ++at) {
			if (*at != nullptr && (*at)->ReplicaWorld() == world) {
				chosen = at;
				break;
			}
		}
		if (chosen == run->Links.end()) {
			for (auto at = run->Links.end(); at != run->Links.begin();) {
				--at;
				if (*at != nullptr && (!blocked || !reserved(**at))) {
					chosen = at;
					break;
				}
			}
			if (chosen == run->Links.end()) {
				Say("there is no client here to remove", engine::core::LogLevel::Warning);
				return false;
			}
		}

		const WorldId replica = (*chosen)->ReplicaWorld();
		if (blocked) {
			if (!reserved(**chosen)) {
				PendingRuns.push_back(
					{replica, RunMode::Edit, false, PendingClientAction::Remove, (*chosen)->ReplicaIdentity()}
				);
			}
			return true;
		}

		CloseClientViewports(replica);

		StopPlayLink(**chosen);
		run->Links.erase(chosen);

		Say("a client left");
		SyncWorldStates();
		return true;
	}

	bool Editor::Claimed(WorldId world, Entity player) const {
		for (const WorldRun &run : Runs) {
			for (const std::unique_ptr<PlayLink> &link : run.Links) {
				if (link == nullptr || !link->IsRunning()) {
					continue;
				}

				// **The link's world, not the run's, and the difference is a
				// teleport.** A `WorldRun` names the scene an author pressed
				// Play on and keeps that name for its whole life; a `PlayLink`
				// inside it re-homes every time its client walks through a
				// portal - `FollowTeleports` stops the old one and starts a new
				// one against the destination, in the same run. So after one
				// crossing the two disagree, and the run's world is the answer
				// to a question nobody asked.
				//
				// **Filtering by the run's world instead compared entity handles
				// across a world boundary**, which is the part that made it a
				// bug rather than an inefficiency. An `ecs::Entity` is an index
				// and a generation *within one store*: two worlds allocate
				// independently, so a player in one and a player in another
				// routinely have the same number - and two worlds built by the
				// same script in the same order have it near enough always.
				//
				// The failure was exactly asymmetric, which is what it looks
				// like when a guard tests the wrong world. Walking from a run's
				// own scene to another one worked: no run named the destination,
				// so the loop skipped everything and the arrival was accepted.
				// Walking *back* did not: the run did name that world, its link
				// was tested, and the far world's player id matched the arriving
				// one - so the arrival read as already claimed, no destination
				// was found, and the client was dropped as lost after
				// `LOST_FRAMES`. The character stood there with nobody in it.
				if (link->AuthorityWorld() != world) {
					continue;
				}

				if (link->Player() == player) {
					return true;
				}
			}
		}
		return false;
	}

	void Editor::FollowTeleports() {
		for (WorldRun &run : Runs) {
			for (std::unique_ptr<PlayLink> &link : run.Links) {
				if (link == nullptr || !link->IsRunning() || link->PlayerName().empty()) {
					continue;
				}
				link->ObservePortalTransfer(*Universe);
				const bool portalTransfer =
					link->PortalTransfer().has_value() &&
					link->PortalTransfer()->Stage != engine::script::PortalTransferStage::Refused;

				// **Still here is the ordinary answer and it costs one lookup.**
				// A teleport is rare and this runs every frame per client, so
				// the fast path has to be a single aliveness check.
				// **The link's own world, not the run's.** They are the same
				// until the first teleport is followed and different after it -
				// asking the run's world would answer "gone" for ever and
				// follow the same teleport on every frame.
				const WorldId living = link->AuthorityWorld();

				bool gone = false;
				Universe->Enter(living, [&](Store &store) { gone = !store.Alive(link->Player()); });
				if (!gone && !portalTransfer) {
					link->Missing() = 0;
					continue;
				}

				link->Missing()++;

				const std::string name = link->PlayerName();

				// Where they went. **Searched rather than told**, because the
				// destination is decided by a script in another world and
				// nothing may carry a handle out of it - what arrived there is a
				// `Player` with this name, built from that world's own classes.
				//
				// **And a name alone is not enough, which cost a wrong world to
				// find out.** Every run names its clients the same way, so a
				// universe with a client in each of seven worlds has seven
				// players called "client 1" - and the first one this walk met
				// was whichever world was created first, never the one the
				// teleport named. So a candidate that some *other* link is
				// already living in is not an arrival; it is somebody else with
				// the same name.
				WorldId destination;
				Entity landed;
				std::unique_ptr<PlayLink> moved;
				std::string error;
				if (portalTransfer) {
					// A receipt identifies one arrival even when several players have
					// the same label. Commit retries may outlive the legacy frame limit.
					moved = link->AdvancePortalArrival(*Universe, Settings.TickRate, error);
					if (!moved) {
						if (!error.empty()) {
							Say("could not follow " + name + ": " + error, engine::core::LogLevel::Error);
						}
						continue;
					}
					destination = moved->AuthorityWorld();
					landed = moved->Player();
				}
				for (const WorldId candidate : portalTransfer ? std::vector<WorldId>{} : Universe->Worlds()) {
					if (candidate == living || IsReplicaWorld(candidate) || Universe->IsRemote(candidate)) {
						continue;
					}

					Universe->Enter(candidate, [&](Store &store) {
						const Entity players = engine::scene::PlayersOf(store);
						if (players == engine::ecs::NULL_ENTITY) {
							return;
						}

						// **Every child of that name, not the first.** The
						// destination has its own client called the same thing,
						// and `FindFirstChild` returns whichever was parented
						// first - which is the resident, never the arrival. The
						// one nobody is living in is the one who has just
						// walked in.
						Entity unclaimed;
						store.EachChild(players, [&](Entity child) {
							if (unclaimed != engine::ecs::NULL_ENTITY) {
								return;
							}
							if (store.InstanceNameOf(child) != engine::core::Name(name)) {
								return;
							}
							if (!Claimed(candidate, child)) {
								unclaimed = child;
							}
						});

						if (unclaimed == engine::ecs::NULL_ENTITY) {
							return;
						}

						destination = candidate;
						landed = unclaimed;
					});

					if (destination.IsValid()) {
						break;
					}
				}

				const WorldId oldReplica = link->ReplicaWorld();
				const uint64_t oldReplicaIdentity = link->ReplicaIdentity();

				if (!destination.IsValid()) {
					// **Not yet is the ordinary answer for a frame or two.** A
					// teleport is routed at one tick's barrier and admitted when
					// the destination's heartbeat next pumps its inbox, so the
					// player is in neither world for at least one tick -
					// `PlayLink::Missing` carries the argument. Giving up here
					// killed every teleport this followed.
					if (link->Missing() < LOST_FRAMES) {
						continue;
					}

					// They left and arrived nowhere this editor can see -
					// a teleport naming a world that does not exist, which the
					// router answers with `NoSuchWorld`. The client has nobody
					// to be, so it goes rather than watching a world it is not
					// in.
					Say(name + " teleported out of every scene here - that client is gone");
					for (ViewportState &view : Extras) {
						if (view.World == oldReplica) {
							view.World = WorldId{};
							view.Follow = NULL_ENTITY;
						}
					}
					StopPlayLink(*link);
					link.reset();
					continue;
				}

				if (!portalTransfer) {
					// The arrival was rebuilt without its client, so its own copy
					// of the interface is made now, as a join makes one.
					Universe->Enter(destination, [landed](Store &store) {
						(void)engine::script::ResetPlayerGui(store, landed);
					});
					moved = std::make_unique<PlayLink>();
					moved->SetBreakpoints(&Breakpoints);
					moved->SetScriptProfiling(ShowScriptProfile);
					moved->SetNetwork(Settings.Network);
					if (!moved->Start(*Universe, destination, Settings.TickRate, error, name, landed)) {
						moved.reset();
					}
				}
				if (!moved) {
					if (!error.empty()) {
						Say("could not follow " + name + ": " + error, engine::core::LogLevel::Error);
					}
					continue;
				}
				const WorldId replica = moved->ReplicaWorld();
				// The client's own half goes with it. A portal shows no loading gui.
				engine::game::TeleportLuggage luggage;
				Universe->Enter(oldReplica, [&luggage](Store &store) {
					luggage = engine::game::PackTeleportLuggage(store);
				});
				if (portalTransfer) luggage.Gui.clear();
				Universe->Enter(replica, [&luggage](Store &store) {
					engine::game::UnpackTeleportLuggage(store, luggage);
				});
				// Retarget before stopping the old link, which closes any views still
				// showing its replica.
				for (ViewportState &view : Extras) {
					if (view.World == oldReplica) {
						view.World = replica;
						view.Follow = NULL_ENTITY;
					}
				}
				// The new portal replica already holds its initial snapshot and camera.
				StopPlayLink(*link);

				Universe->Enter(replica, [this](engine::ecs::Store &store) {
					ApplyKnownContentFacts(store);
				});
				HandSourceRoot(destination, replica);
				StartPlaytestPlugins(replica, PluginRunTarget::PlaytestClient);

				link = std::move(moved);
				// A removal accepted while the departing plugin closed belongs to
				// this same client after the portal handoff.
				const auto followRemoval = [&](std::deque<PendingRunAction> &actions) {
					for (PendingRunAction &action : actions) {
						if (action.Client == PendingClientAction::Remove && action.World == oldReplica &&
							action.ClientIdentity == oldReplicaIdentity) {
							action.World = replica;
							action.ClientIdentity = link->ReplicaIdentity();
						}
					}
				};
				followRemoval(PendingRuns);
				followRemoval(ReadyRuns);
				Say(name + " arrived in '" + std::string(Label(Universe->NameOf(destination))) + "'");
			}

			// **The links that gave up, dropped after the walk rather than
			// during it.** Erasing from a vector being iterated is the bug this
			// avoids by construction, and a null in the list is already a case
			// every reader here handles.
			run.Links.erase(
				std::remove_if(
					run.Links.begin(),
					run.Links.end(),
					[](const std::unique_ptr<PlayLink> &link) { return link == nullptr; }
				),
				run.Links.end()
			);
		}
	}

}
