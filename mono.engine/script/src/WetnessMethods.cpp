// See `WetnessMethods.hpp`.

#include "WetnessMethods.hpp"

#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/deform/MeshTracker.hpp>
#include <engine/scene/environment/SurfaceWetness.hpp>
#include <engine/script/ScriptCall.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

namespace engine::script {
	namespace {
		void RequireWetness(ScriptCall &call, const char *method) {
			if (call.World().Get<scene::SurfaceWetness>(call.Subject()) == nullptr)
				call.Raise((std::string(method) + " needs a SurfaceWetness").c_str());
		}

		core::Vector3 PointArgument(ScriptCall &call, size_t argument, const char *method) {
			ScriptValue value;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadValue(argument, value, why)) call.Raise(Describe(why));
			const auto &point = value.Vector;
			if (value.Tag != ValueTag::Vector3 || !std::isfinite(point.X) || !std::isfinite(point.Y) ||
				!std::isfinite(point.Z))
				call.Raise((std::string(method) + " needs a finite Vector3 point").c_str());
			return point;
		}

		float RadiusArgument(ScriptCall &call, size_t argument, const char *method) {
			const double radius = call.AsNumber(argument);
			if (!(radius > 0.0) || !std::isfinite(radius))
				call.Raise((std::string(method) + " needs a positive radius").c_str());
			return static_cast<float>(radius);
		}

		ScriptValue Number(double value) {
			ScriptValue out(ValueTag::Number);
			out.Number = value;
			return out;
		}
	}

	void WetnessSplash(ScriptCall &call) {
		RequireWetness(call, "Splash");
		scene::WetnessStroke stroke;
		stroke.Point = PointArgument(call, 0, "Splash");
		stroke.Radius = RadiusArgument(call, 1, "Splash");
		const double amount = call.IsNil(2) ? 1.0 : call.AsNumber(2);
		if (!std::isfinite(amount) || amount < 0.0) call.Raise("Splash needs an amount from 0");
		stroke.Amount = static_cast<float>(std::min(amount, 1.0));
		stroke.Kind = scene::WetnessStrokeKind::Splash;
		(void)scene::AddWetnessStroke(call.World(), call.Subject(), stroke);
	}

	void WetnessWipe(ScriptCall &call) {
		RequireWetness(call, "Wipe");
		scene::WetnessStroke stroke;
		stroke.Point = PointArgument(call, 0, "Wipe");
		stroke.Radius = RadiusArgument(call, 1, "Wipe");
		stroke.Kind = scene::WetnessStrokeKind::Wipe;
		(void)scene::AddWetnessStroke(call.World(), call.Subject(), stroke);
	}

	void WetnessSetDrops(ScriptCall &call) {
		RequireWetness(call, "SetDrops");
		constexpr size_t stride = scene::WETNESS_DROP_FLOATS * sizeof(float);
		const std::vector<std::byte> bytes = call.AsBytes(0, scene::MAX_WETNESS_DROPS * stride * 4);
		std::vector<scene::WetnessDrop> drops;
		if (!scene::ReadWetnessDrops(bytes, drops)) call.Raise("SetDrops needs five float32 per drop");
		(void)scene::SetWetnessDrops(call.World(), call.Subject(), std::move(drops));
	}

	void WetnessGetWetness(ScriptCall &call) {
		RequireWetness(call, "GetWetness");
		auto &store = call.World();
		const auto *reading = store.Get<scene::SurfaceWetnessReading>(call.Subject());
		std::array<float, 4> values{};
		if (reading != nullptr) {
			values = {
				reading->MeanFilm, reading->MeanSoak, reading->MeanDrops, reading->Readings > 0 ? 1.0f : 0.0f
			};
			if (!call.IsNil(0)) {
				ecs::AttributeValue at;
				call.ReadAttribute(0, at);
				core::Vector2 uv;
				if (at.Type == ecs::PropertyType::Vector2) {
					uv = at.Vector2;
				} else {
					if (at.Type != ecs::PropertyType::Vector3)
						call.Raise("GetWetness takes a Vector2 UV or a Vector3 point");
					const core::Vector3 point = at.Vector3;
					const auto hit = scene::ClosestOnMesh(store, store.ParentOf(call.Subject()), point);
					if (!hit) call.Raise("GetWetness needs a UV, or a parent whose mesh this world holds");
					uv = hit->Point.UV;
				}
				values = scene::SampleWetnessReading(*reading, uv);
			}
		}
		ScriptValue out(ValueTag::Map);
		out.Entries.emplace_back("Film", Number(values[0]));
		out.Entries.emplace_back("Soak", Number(values[1]));
		out.Entries.emplace_back("Drops", Number(values[2]));
		out.Entries.emplace_back("Covered", Number(values[3]));
		out.Entries.emplace_back("Readings", Number(reading != nullptr ? double(reading->Readings) : 0.0));
		call.ReturnValue(out);
	}
}
