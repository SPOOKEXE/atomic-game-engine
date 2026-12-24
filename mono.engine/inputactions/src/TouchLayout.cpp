#include <engine/inputactions/TouchLayout.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace engine::inputactions {

	namespace {
		constexpr std::array<std::string_view, static_cast<size_t>(TouchControlKind::Count)> KIND_NAMES{
			"Button", "Stick"
		};
		constexpr float STANDARD_SIZE = 70.0f;

		void Lay(TouchPlacement &over, const TouchPlacement &change) {
			if (change.Anchor) over.Anchor = change.Anchor;
			if (change.Offset) over.Offset = change.Offset;
			if (change.Size) over.Size = change.Size;
			if (change.Area) over.Area = change.Area;
		}

		// Keeps a span of `size` about `centre` inside `low` to `low + room`, or in the
		// middle of a room it is too large for.
		float Within(float centre, float size, float low, float room) {
			if (size >= room) return low + room * 0.5f;
			return std::clamp(centre, low + size * 0.5f, low + room - size * 0.5f);
		}

		bool Between(const core::Vector2 &point, const core::Vector2 &low, const core::Vector2 &high) {
			return point.X >= low.X && point.Y >= low.Y && point.X <= high.X && point.Y <= high.Y;
		}
	}

	std::string_view Describe(TouchControlKind kind) {
		return kind < TouchControlKind::Count ? KIND_NAMES[static_cast<size_t>(kind)] : std::string_view{};
	}

	std::string TouchControlPath(std::string_view name) {
		std::string path = "virtual/";
		path.append(TOUCH_DEFINITION).append("/").append(TOUCH_INSTANCE).append("/").append(name);
		return path;
	}

	bool PlacedTouchControl::Hit(const core::Vector2 &point, TouchControlKind kind) const {
		if (kind == TouchControlKind::Stick) {
			if (HasArea) return Between(point, AreaLow, AreaHigh);
			// A thumb that lands beside a stick means it.
			return (point - Centre).Magnitude() <= Radius() * 2.0f;
		}
		const float reach = std::max(Size, MINIMUM_TOUCH_TARGET) * 0.5f;
		return Between(point, {Centre.X - reach, Centre.Y - reach}, {Centre.X + reach, Centre.Y + reach});
	}

	bool IsLargeTouchScreen(const TouchScreen &screen) {
		return std::min(screen.Size.X, screen.Size.Y) > LARGE_TOUCH_SCREEN;
	}

	bool IsUprightTouchScreen(const TouchScreen &screen) {
		return screen.Size.Y > screen.Size.X;
	}

	TouchPlacement PlacementOn(const TouchControlDefinition &control, const TouchScreen &screen) {
		TouchPlacement place = control.Place;
		if (IsLargeTouchScreen(screen)) Lay(place, control.Large);
		if (IsUprightTouchScreen(screen)) Lay(place, control.Portrait);
		return place;
	}

	PlacedTouchControl PlaceTouchControl(const TouchControlDefinition &control, const TouchScreen &screen) {
		const TouchPlacement place = PlacementOn(control, screen);

		core::Vector2 anchor = place.Anchor.value_or(core::Vector2{1.0f, 1.0f});
		core::Vector2 offset = place.Offset.value_or(core::Vector2{}) * screen.Scale;
		if (screen.Mirrored) {
			anchor.X = 1.0f - anchor.X;
			offset.X = -offset.X;
		}
		PlacedTouchControl placed;
		const float wanted = place.Size.value_or(STANDARD_SIZE) * screen.Scale;
		placed.Size = std::min(wanted, std::min(screen.Size.X, screen.Size.Y));
		const core::Vector2 centre =
			screen.Low + core::Vector2{anchor.X * screen.Size.X, anchor.Y * screen.Size.Y} + offset;
		placed.Centre = {
			Within(centre.X, placed.Size, screen.Low.X, screen.Size.X),
			Within(centre.Y, placed.Size, screen.Low.Y, screen.Size.Y)
		};
		placed.Moved = placed.Size != wanted || placed.Centre != centre;
		if (control.Kind != TouchControlKind::Stick || !place.Area) return placed;

		TouchArea area = *place.Area;
		if (screen.Mirrored) area.Low.X = 1.0f - area.Low.X - area.Size.X;
		placed.HasArea = true;
		placed.AreaLow = {
			screen.Low.X + area.Low.X * screen.Size.X, screen.Low.Y + area.Low.Y * screen.Size.Y
		};
		placed.AreaHigh = {
			placed.AreaLow.X + area.Size.X * screen.Size.X, placed.AreaLow.Y + area.Size.Y * screen.Size.Y
		};
		// An area at the edge of the safe part goes on to the edge of the screen: a thumb
		// may land beside a notch.
		constexpr float EDGE = 1e-3f;
		if (area.Low.X <= EDGE) placed.AreaLow.X = std::min(placed.AreaLow.X, screen.WholeLow.X);
		if (area.Low.Y <= EDGE) placed.AreaLow.Y = std::min(placed.AreaLow.Y, screen.WholeLow.Y);
		if (area.Low.X + area.Size.X >= 1.0f - EDGE)
			placed.AreaHigh.X = std::max(placed.AreaHigh.X, screen.WholeLow.X + screen.WholeSize.X);
		if (area.Low.Y + area.Size.Y >= 1.0f - EDGE)
			placed.AreaHigh.Y = std::max(placed.AreaHigh.Y, screen.WholeLow.Y + screen.WholeSize.Y);
		return placed;
	}

	TouchControlDefinition ContextButtonPlace(size_t index) {
		// Around the jump button's place: beside it, then over it, then further out.
		struct Place {
			core::Vector2 Small;
			core::Vector2 Large;
		};
		static constexpr std::array<Place, MAXIMUM_CONTEXT_BUTTONS> PLACES{{
			{{-130.0f, -40.0f}, {-230.0f, -110.0f}},
			{{-118.0f, -104.0f}, {-215.0f, -215.0f}},
			{{-54.0f, -128.0f}, {-110.0f, -270.0f}},
			{{-194.0f, -40.0f}, {-330.0f, -110.0f}},
			{{-182.0f, -104.0f}, {-320.0f, -215.0f}},
			{{-118.0f, -168.0f}, {-215.0f, -320.0f}},
			{{-54.0f, -192.0f}, {-110.0f, -375.0f}},
		}};
		constexpr float SMALL_SIZE = 56.0f;
		constexpr float LARGE_SIZE = 90.0f;
		const Place &place = PLACES[std::min(index, PLACES.size() - 1)];
		TouchControlDefinition control;
		control.Place.Anchor = core::Vector2{1.0f, 1.0f};
		control.Place.Offset = place.Small;
		control.Place.Size = SMALL_SIZE;
		control.Large.Offset = place.Large;
		control.Large.Size = LARGE_SIZE;
		return control;
	}

	bool TouchControlsOverlap(const PlacedTouchControl &left, const PlacedTouchControl &right) {
		const core::Vector2 apart = left.Centre - right.Centre;
		const float reach = (left.Size + right.Size) * 0.5f;
		return std::abs(apart.X) < reach && std::abs(apart.Y) < reach && apart.Magnitude() < reach;
	}
}
