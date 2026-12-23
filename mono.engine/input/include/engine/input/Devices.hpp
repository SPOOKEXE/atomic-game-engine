#pragma once

// SDL's devices and events as the engine's own: which keyboards, mice, pads and
// joysticks are here, and each thing they did, in order, with the time of it.
//
// `Translator` owns one and shows it every event it translates. A host hands
// `Devices` and `Events` to `inputactions::FeedInputActions` right after it wrote
// the world's rows.
//
// **What a device identifies itself by stays here.** A serial number becomes a
// hash salted with a number of this machine's, or of this run's until a host gives
// one with `SetSalt`. It matches a pad that comes back and says nothing to anybody
// else. SDL's device paths are not read at all.
//
// @tier L12 · client

#include <engine/inputactions/Device.hpp>
#include <engine/scene/characters/Input.hpp>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_scancode.h>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace engine::input {

	// The devices of this process and what they did since the last frame.
	//
	// @since v0.28
	class DeviceAdapter {
	  public:
		// More events than this in one frame are dropped, and every device is told
		// to let go.
		static constexpr size_t MAXIMUM_EVENTS = 1024;

		DeviceAdapter();

		// Makes the fingerprints of the pads that come from now on the ones another run
		// with this salt made. Without it they are this run's own.
		void SetSalt(uint64_t salt) {
			Salt = salt;
		}

		// Forgets the last frame's events.
		void BeginFrame();

		// Takes one event the translator has just handled.
		//
		// @param synthetic   Whether automation made it.
		// @param pad         The controller slot the event is about, or
		//                    `scene::MAX_CONTROLLERS`.
		// @param controllers The rows as the event left them.
		void Observe(
			const SDL_Event &event, bool synthetic, size_t pad, const scene::ControllerState &controllers
		);

		// Takes back what only synthetic events hold: a `Cancel` for each such control, so
		// that an action reads as cancelled and not as let go. The person's stay.
		void CancelSynthetic();

		// Lets go of everything, cancelling what it was doing.
		void ReleaseAll();

		// Every device, connected or not.
		const inputactions::DeviceRegistry &Devices() const {
			return Registry;
		}

		// What they did since `BeginFrame`, in order.
		std::span<const inputactions::PhysicalEvent> Events() const {
			return Pending;
		}

		// SDL's number for the joystick at a controller slot, or zero.
		SDL_JoystickID JoystickAt(size_t pad) const {
			return Pads[pad].Id;
		}

		// Frames that had more events than fit.
		uint64_t Overflows() const {
			return OverflowCount;
		}

	  private:
		// What people and automation each hold, so one letting go of a key the
		// other still holds is no release.
		struct Held {
			scene::KeyBits Keys;
			scene::KeyBits Places;
			uint8_t Buttons = 0;
		};
		// What has been told of one pad.
		struct Pad {
			uint32_t Buttons = 0;
			std::array<float, static_cast<size_t>(scene::ControllerAxis::Count)> Axes{};
			SDL_JoystickID Id = 0;
		};

		// What has been told of the pen. SDL numbers each end and each pen apart, and one
		// at a time is followed.
		struct Pen {
			SDL_PenID Id = 0;
			// By `inputactions::PenButton`.
			uint8_t Buttons = 0;
			// By `ControlDescription::Index`, past the position.
			std::array<float, 9> Axes{};
			// Where it last was, once it has said so.
			std::optional<core::Vector2> At;
		};

		void Push(
			uint8_t device,
			inputactions::ControlId control,
			inputactions::PhysicalEventKind kind,
			const inputactions::ActionValue &value,
			bool synthetic,
			bool fromPen = false
		);
		void PushDigital(
			uint8_t device, inputactions::ControlId control, bool down, bool synthetic, bool fromPen = false
		);
		void ObserveKey(const SDL_KeyboardEvent &key, bool down, bool synthetic);
		void Arrive(size_t pad, SDL_JoystickID id, bool mapped);
		void Leave(size_t pad);
		void ObserveGamepad(size_t pad, const scene::ControllerSlot &row, bool synthetic);
		void ObserveJoystick(const SDL_Event &event, size_t pad, bool synthetic);
		void ObservePen(const SDL_Event &event, bool synthetic);
		void ObservePenAxis(const SDL_PenAxisEvent &event, bool synthetic);
		void SetPenButton(inputactions::PenButton button, bool down, bool synthetic);
		void SetPenAxis(size_t index, float value, bool synthetic);
		// The pen is out of reach, or another took its place: whatever it held is lost.
		void LiftPen(bool synthetic);

		inputactions::DeviceRegistry Registry;
		std::vector<inputactions::PhysicalEvent> Pending;
		// By origin: a person's, then automation's.
		std::array<Held, 2> HeldBy;
		std::array<Pad, scene::MAX_CONTROLLERS> Pads;
		Pen Stylus;
		uint64_t Now = 0;
		uint64_t Sequence = 0;
		uint64_t Salt = 0;
		uint64_t OverflowCount = 0;
	};

	// The key a place on the board is on a US keyboard, whatever this layout
	// prints there, or `Unknown`.
	scene::KeyCode PlaceOf(SDL_Scancode code);
}
