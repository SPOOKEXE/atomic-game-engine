#include <engine/inputactions/Calibration.hpp>
#include <engine/inputactions/Profile.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace engine::inputactions {

	namespace {
		// The shortest way from rest to an end that is taken for one. Less is an axis
		// nobody moved, or one too broken to stretch.
		constexpr float LEAST_TRAVEL = 0.4f;
		// The furthest from its true rest an axis may be let go. More is a person who was
		// holding it, or a throttle, which has no rest.
		constexpr float MOST_REST = 0.4f;
		// What is not worth correcting.
		constexpr float NEAR = 0.03f;
		// The part of the way seen that counts as all of it, so that the next push does
		// not have to be the hardest one again.
		constexpr float REACHED = 0.98f;

		bool IsClose(float left, float right) {
			return std::abs(left - right) <= NEAR;
		}
	}

	float AxisReach::Correct(float reported) const {
		if (reported >= Rest) return High > Rest ? std::min((reported - Rest) / (High - Rest), 1.0f) : 0.0f;
		return Rest > Low ? std::max((reported - Rest) / (Rest - Low), -1.0f) : 0.0f;
	}

	std::optional<AxisReach> NominalReach(const ControlDescription &control) {
		if (control.Storage != ControlStorage::Analog) return std::nullopt;
		if (control.Path.starts_with("gamepad/trigger/")) return AxisReach{0.0f, 0.0f, 1.0f};
		if (control.Path.starts_with("gamepad/stick/") || control.Path.starts_with("joystick/axis/"))
			return AxisReach{};
		return std::nullopt;
	}

	void ClampCalibrations(std::vector<PadCalibration> &calibrations) {
		std::vector<PadCalibration> kept;
		for (PadCalibration &row : calibrations) {
			if (kept.size() >= MAXIMUM_PAD_MODELS) break;
			if (!IsModel(row.Model) || std::ranges::count(kept, row.Model, &PadCalibration::Model) != 0)
				continue;
			row.Name = SanitizedDeviceName(row.Name);
			std::vector<AxisCalibration> axes;
			for (AxisCalibration &axis : row.Axes) {
				const ControlDescription *control = DescriptionOf(FindControl(axis.Control));
				if (control == nullptr ||
					std::ranges::count(axes, control->Path, &AxisCalibration::Control) != 0)
					continue;
				const std::optional<AxisReach> nominal = NominalReach(*control);
				const AxisReach &reach = axis.Reach;
				if (!nominal || !std::isfinite(reach.Low) || !std::isfinite(reach.Rest) ||
					!std::isfinite(reach.High))
					continue;
				const bool both = nominal->Low < nominal->Rest;
				const bool fits =
					reach.Low >= nominal->Low && reach.High <= nominal->High &&
					reach.High - reach.Rest >= LEAST_TRAVEL / 2.0f &&
					(both ? reach.Rest - reach.Low >= LEAST_TRAVEL / 2.0f : reach.Rest >= reach.Low);
				if (!fits) continue;
				axes.push_back({control->Path, {both ? reach.Low : reach.Rest, reach.Rest, reach.High}});
			}
			row.Axes = std::move(axes);
			if (!row.Axes.empty()) kept.push_back(std::move(row));
		}
		calibrations = std::move(kept);
	}

	CalibrationSession::CalibrationSession(
		const DeviceRecord &device, const DeviceLevels &levels, uint64_t tick
	)
		: Pad(device.Handle), Model(ModelOf(device)), Name(device.DisplayName),
		  RestsUntil(tick + REST_TICKS) {
		for (const ControlDescription &control : Controls()) {
			if (control.Device != device.Kind) continue;
			// A joystick says how many axes it has. A mapped pad has them all.
			if (device.Kind == DeviceKind::Joystick && control.Index >= device.AxisCount) continue;
			const std::optional<AxisReach> nominal = NominalReach(control);
			if (!nominal) continue;
			const float now = levels.Analog[control.Index];
			Axes.push_back({&control, *nominal, now, now, now});
		}
	}

	void CalibrationSession::Take(const DeviceLevels &levels) {
		for (Axis &axis : Axes) {
			const float now = levels.Analog[axis.Control->Index];
			axis.Least = std::min(axis.Least, now);
			axis.Most = std::max(axis.Most, now);
		}
	}

	void CalibrationSession::Advance(uint64_t tick) {
		if (Now != Phase::Resting || tick < RestsUntil) return;
		Now = Phase::Moving;
		for (Axis &axis : Axes) {
			axis.Rest = (axis.Least + axis.Most) * 0.5f;
			axis.Least = axis.Most = axis.Rest;
		}
	}

	AxisReach CalibrationSession::Found(const Axis &axis) const {
		AxisReach reach = axis.Nominal;
		if (std::abs(axis.Rest - reach.Rest) > MOST_REST) return reach;
		reach.Rest = axis.Rest;
		if (axis.Nominal.Low == axis.Nominal.Rest)
			reach.Low = reach.Rest;
		else if (reach.Rest - axis.Least >= LEAST_TRAVEL)
			reach.Low = reach.Rest - (reach.Rest - axis.Least) * REACHED;
		if (axis.Most - reach.Rest >= LEAST_TRAVEL)
			reach.High = reach.Rest + (axis.Most - reach.Rest) * REACHED;
		const AxisReach &nominal = axis.Nominal;
		const bool isTrue = IsClose(reach.Low, nominal.Low) && IsClose(reach.Rest, nominal.Rest) &&
							IsClose(reach.High, nominal.High);
		return isTrue ? nominal : reach;
	}

	PadCalibration CalibrationSession::Result() const {
		PadCalibration result{Model, Name, {}};
		if (Now == Phase::Resting) return result;
		for (const Axis &axis : Axes) {
			const AxisReach reach = Found(axis);
			if (reach != axis.Nominal) result.Axes.push_back({axis.Control->Path, reach});
		}
		return result;
	}

	size_t CalibrationSession::AxesMoved() const {
		if (Now == Phase::Resting) return 0;
		return static_cast<size_t>(std::ranges::count_if(Axes, [](const Axis &axis) {
			const bool up = axis.Most - axis.Rest >= LEAST_TRAVEL;
			const bool both = axis.Nominal.Low < axis.Nominal.Rest;
			return up && (!both || axis.Rest - axis.Least >= LEAST_TRAVEL);
		}));
	}
}
