// See `WaterMethods.hpp`.

#include "WaterMethods.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/water/RoundWater.hpp>
#include <engine/water/WaterStep.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <string>

namespace engine::script {
	namespace {
		core::Vector3 WaterPlace(ScriptCall &call, size_t argument, const char *method) {
			ScriptValue value;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadValue(argument, value, why)) call.Raise(Describe(why));
			const auto &place = value.Vector;
			if (value.Tag != ValueTag::Vector3 || !std::isfinite(place.X + place.Y + place.Z))
				call.Raise((std::string(method) + " needs a finite Vector3 position").c_str());
			return place;
		}

		// The waters of the body the method is called on. One that fills the ground has
		// many, which stand side by side in the field.
		std::span<const water::CompiledWater> WaterSubject(ScriptCall &call, const char *method) {
			if (call.World().Get<scene::WaterBody>(call.Subject()) == nullptr)
				call.Raise((std::string(method) + " needs a WaterBody").c_str());
			const water::WaterField &field = water::CurrentWater(call.World());
			return std::ranges::equal_range(
				field.Bodies, call.Subject().Id, {}, [](const water::CompiledWater &water) {
					return water.Body.Id;
				}
			);
		}

		ScriptValue WaterNumber(double number) {
			ScriptValue value(ValueTag::Number);
			value.Number = number;
			return value;
		}

		ScriptValue WaterVector(const core::Vector3 &vector) {
			ScriptValue value(ValueTag::Vector3);
			value.Vector = vector;
			return value;
		}

		ScriptValue WaterInstance(ecs::Entity entity) {
			ScriptValue value(ValueTag::Instance);
			value.Instance = entity;
			return value;
		}

		void ReturnWater(ScriptCall &call, const std::optional<water::WaterSample> &sample) {
			if (!sample) return call.ReturnNil();
			ScriptValue out(ValueTag::Map);
			out.Entries.emplace_back("Body", WaterInstance(sample->Body));
			out.Entries.emplace_back("Height", WaterNumber(sample->Height));
			out.Entries.emplace_back("RestHeight", WaterNumber(sample->RestHeight));
			out.Entries.emplace_back("Depth", WaterNumber(sample->Depth));
			out.Entries.emplace_back("Normal", WaterVector(sample->Normal));
			out.Entries.emplace_back("Velocity", WaterVector(sample->Velocity));
			out.Entries.emplace_back("Rapids", WaterNumber(sample->Rapids));
			call.ReturnValue(out);
		}
	}

	void WorkspaceGetWaterAt(ScriptCall &call) {
		const core::Vector3 place = WaterPlace(call, 0, "GetWaterAt");
		ReturnWater(call, water::CurrentWater(call.World()).At(place));
	}

	void WaterGetSurfaceAt(ScriptCall &call) {
		const auto waters = WaterSubject(call, "GetSurfaceAt");
		const core::Vector3 place = WaterPlace(call, 0, "GetSurfaceAt");
		std::optional<water::WaterSample> highest;
		for (const water::CompiledWater &water : waters)
			if (const auto sample = water.At(place); sample && (!highest || sample->Height > highest->Height))
				highest = sample;
		// Seas and lakes of planets, which it only speaks for.
		if (const auto &round = water::CurrentWater(call.World()).Round; waters.empty() && round != nullptr)
			if (const auto sample = round->At(place); sample && sample->Body == call.Subject())
				highest = sample;
		ReturnWater(call, highest);
	}

	void WaterGetVolume(ScriptCall &call) {
		double cubicMetres = 0.0;
		for (const water::CompiledWater &water : WaterSubject(call, "GetVolume"))
			cubicMetres += static_cast<double>(water.Volume());
		call.ReturnNumber(cubicMetres);
	}

	void WaterAddWater(ScriptCall &call) {
		if (call.World().Get<scene::WaterBody>(call.Subject()) == nullptr)
			call.Raise("AddWater needs a WaterBody");
		if (call.World().AdoptOnly()) call.Raise("AddWater can only be called on the server");
		const double cubicMetres = call.AsNumber(0);
		if (!std::isfinite(static_cast<float>(cubicMetres)))
			call.Raise("AddWater needs a finite number of cubic metres");
		core::Vector3 place;
		if (!call.IsNil(1)) {
			place = WaterPlace(call, 1, "AddWater");
		} else if (const auto *placed = call.World().Get<scene::Transform>(call.Subject())) {
			place = placed->Frame.Position;
		}
		const double radius = call.IsNil(2) ? 1.0 : call.AsNumber(2);
		if (!(radius > 0.0) || !std::isfinite(static_cast<float>(radius)))
			call.Raise("AddWater needs a positive radius");
		call.ReturnBoolean(
			water::AddWater(
				call.World(),
				call.Subject(),
				static_cast<float>(cubicMetres),
				place,
				static_cast<float>(radius)
			)
		);
	}

	void PartGetWaterContact(ScriptCall &call) {
		if (call.World().Get<scene::Collider>(call.Subject()) == nullptr)
			call.Raise("GetWaterContact needs a part");
		const water::WetBody *wet = water::WetBodyOf(call.World(), call.Subject());
		if (wet == nullptr) return call.ReturnNil();
		ScriptValue out(ValueTag::Map);
		out.Entries.emplace_back("Body", WaterInstance(wet->Body));
		out.Entries.emplace_back("Submerged", WaterNumber(wet->Submerged));
		out.Entries.emplace_back("SurfaceHeight", WaterNumber(wet->SurfaceY));
		out.Entries.emplace_back("Impact", WaterNumber(wet->Impact));
		call.ReturnValue(out);
	}
}
