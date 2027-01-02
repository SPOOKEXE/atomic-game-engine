#pragma once

// How the axes of one model of pad really read, and how a person finds it out.
//
// A worn stick rests beside its centre and a cheap one never reaches the end. A
// calibration says where each axis rests and how far it goes, and the levels every
// action reads are corrected by it. It is about the device and not about a game or a
// player, so one machine keeps one, and what a script reads of a raw pad is left as
// the pad gave it.
//
// @tier L8 · shared

#include <engine/inputactions/Control.hpp>
#include <engine/inputactions/Device.hpp>
#include <engine/inputactions/State.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::inputactions {

	// Where one axis rests and how far it goes, in what the pad reports.
	//
	// @since v0.28
	struct AxisReach {
		// The least it reports. The same as `Rest` for a trigger, which goes one way.
		float Low = -1.0f;
		// What it reports let go.
		float Rest = 0.0f;
		// The most it reports.
		float High = 1.0f;

		// A report as a true pad would have made it.
		float Correct(float reported) const;

		// Whether two are the same.
		bool operator==(const AxisReach &) const = default;
	};

	// What a control reports on a true pad, or nothing for one that is not a single axis
	// of a pad or a joystick.
	std::optional<AxisReach> NominalReach(const ControlDescription &control);

	// One axis that does not read true.
	//
	// @since v0.28
	struct AxisCalibration {
		// Its control path, such as `gamepad/stick/left/x`.
		std::string Control;
		// How it reads.
		AxisReach Reach;

		// Whether two are the same.
		bool operator==(const AxisCalibration &) const = default;
	};

	// The axes of one model of pad that do not read true.
	//
	// @since v0.28
	struct PadCalibration {
		// Which model, as `ModelOf` has it.
		std::string Model;
		// What a person reads for it.
		std::string Name;
		// The axes, each once.
		std::vector<AxisCalibration> Axes;

		// Whether two are the same.
		bool operator==(const PadCalibration &) const = default;
	};

	// Drops what no pad could mean: a model named twice or not at all, a control that is
	// no axis, and a reach too short to divide by.
	void ClampCalibrations(std::vector<PadCalibration> &calibrations);

	// Finds out how one pad reads, from what it reports while a person first leaves it
	// alone and then moves everything as far as it goes.
	//
	// @since v0.28
	class CalibrationSession {
	  public:
		// Where it stands.
		enum class Phase : uint8_t {
			// Nobody should touch the pad.
			Resting,
			// Every stick is taken all the way round and every trigger pulled.
			Moving,
		};

		// How long the pad is left alone.
		static constexpr uint32_t REST_TICKS = 60;

		// @param levels What the pad reports now.
		CalibrationSession(const DeviceRecord &device, const DeviceLevels &levels, uint64_t tick);

		// Follows what the pad reports.
		void Take(const DeviceLevels &levels);

		// Ends the rest once it was long enough.
		void Advance(uint64_t tick);

		// What it found. No axes when the pad reads true.
		PadCalibration Result() const;

		// Which pad, and where it stands.
		//@{
		DeviceHandle Device() const {
			return Pad;
		}
		Phase Stage() const {
			return Now;
		}
		//@}

		// How many of the pad's axes have been moved far enough to say something, and
		// how many it has.
		//@{
		size_t AxesMoved() const;
		size_t AxisCount() const {
			return Axes.size();
		}
		//@}

	  private:
		struct Axis {
			const ControlDescription *Control = nullptr;
			AxisReach Nominal;
			// The least and the most seen in this phase, and the middle of the rest.
			//@{
			float Least = 0.0f;
			float Most = 0.0f;
			float Rest = 0.0f;
			//@}
		};

		AxisReach Found(const Axis &axis) const;

		DeviceHandle Pad;
		std::string Model;
		std::string Name;
		std::vector<Axis> Axes;
		uint64_t RestsUntil = 0;
		Phase Now = Phase::Resting;
	};
}
