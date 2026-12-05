// See `MeshDeformMethods.hpp`.

#include "MeshDeformMethods.hpp"

#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/deform/MeshDeformers.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/SkinContactEvents.hpp>

#include <cmath>
#include <optional>

namespace engine::script {
	namespace {
		ScriptValue Number(double value) {
			ScriptValue out(ValueTag::Number);
			out.Number = value;
			return out;
		}

		ScriptValue Vector(const core::Vector3 &value) {
			ScriptValue out(ValueTag::Vector3);
			out.Vector = value;
			return out;
		}

		ScriptValue Text(std::string_view value) {
			ScriptValue out(ValueTag::String);
			out.Text = value;
			return out;
		}

		// Marks the request, so a presenting side reads the part back, and
		// returns what it last read, or the CPU evaluation when it has read nothing.
		const scene::DeformReadback &Readback(ScriptCall &call, const char *method) {
			ecs::Store &store = call.World();
			const ecs::Entity part = call.Subject();
			if (store.Get<scene::Visual>(part) == nullptr)
				call.Raise((std::string(method) + " needs a part that draws a mesh").c_str());
			if (store.Get<scene::DeformReadback>(part) == nullptr) store.Set(part, scene::DeformReadback{});
			scene::DeformReadback &readback = *store.GetMutable<scene::DeformReadback>(part);
			readback.RequestedAt = store.Time().Elapsed;
			if (readback.ReadAt < 0.0) {
				scene::DeformedMesh evaluated;
				if (scene::EvaluateDeformedMesh(store, part, evaluated)) {
					readback.Positions = std::move(evaluated.Positions);
					readback.Attributes = std::move(evaluated.Attributes);
				}
			}
			return readback;
		}

		// The contacts of the subject SkinContact, read back or evaluated.
		std::vector<scene::ContactReport> Contacts(ScriptCall &call, const char *method) {
			ecs::Store &store = call.World();
			const ecs::Entity contact = call.Subject();
			if (store.Get<scene::SkinContact>(contact) == nullptr)
				call.Raise((std::string(method) + " needs a SkinContact").c_str());
			if (const auto *state = store.Get<scene::SkinContactState>(contact);
				state && state->ReadAt >= 0.0)
				return state->Contacts;
			scene::DeformedMesh evaluated;
			if (!scene::EvaluateDeformedMesh(store, store.ParentOf(contact), evaluated)) return {};
			for (auto &[source, reports] : evaluated.Contacts)
				if (source == contact.Id) return reports;
			return {};
		}
	}

	void MeshDeformGetPositions(ScriptCall &call) {
		const scene::DeformReadback &readback = Readback(call, "GetDeformedPositionsAsync");
		ScriptValue out(ValueTag::Array);
		out.Items.reserve(readback.Positions.size());
		for (const core::Vector3 &position : readback.Positions)
			out.Items.push_back(Vector(position));
		call.ReturnValue(out);
	}

	void MeshDeformGetAttributes(ScriptCall &call) {
		const double channel = call.AsNumber(0);
		if (!(channel >= 0.0 && channel <= 3.0) || std::floor(channel) != channel)
			call.Raise("GetDeformedAttributesAsync takes a channel from 0 to 3");
		const scene::DeformReadback &readback = Readback(call, "GetDeformedAttributesAsync");
		ScriptValue out(ValueTag::Array);
		const size_t count = readback.Attributes.size() / 16;
		out.Items.reserve(count * 4);
		for (size_t vertex = 0; vertex < count; ++vertex)
			for (size_t component = 0; component < 4; ++component)
				out.Items.push_back(
					Number(readback.Attributes[vertex * 16 + size_t(channel) * 4 + component])
				);
		call.ReturnValue(out);
	}

	void MeshDeformGetReadTime(ScriptCall &call) {
		// Asking keeps the readback going, as the two calls above do, without
		// building their arrays.
		ecs::Store &store = call.World();
		const ecs::Entity part = call.Subject();
		if (store.Get<scene::Visual>(part) == nullptr)
			call.Raise("GetDeformedReadTime needs a part that draws a mesh");
		if (store.Get<scene::DeformReadback>(part) == nullptr) store.Set(part, scene::DeformReadback{});
		scene::DeformReadback &readback = *store.GetMutable<scene::DeformReadback>(part);
		readback.RequestedAt = store.Time().Elapsed;
		call.ReturnNumber(readback.ReadAt);
	}

	void SkinContactGetContacts(ScriptCall &call) {
		const ecs::Store &store = call.World();
		ScriptValue out(ValueTag::Array);
		for (const scene::ContactReport &report : Contacts(call, "GetContacts")) {
			const ecs::Entity contactor(report.Contactor);
			const auto *name = store.Alive(contactor) ? store.Get<ecs::InstanceName>(contactor) : nullptr;
			ScriptValue row(ValueTag::Map);
			row.Entries = {
				{"Contactor", Text(name != nullptr ? name->Value.Text() : std::string_view())},
				{"Point", Vector(report.Point)},
				{"Normal", Vector(report.Normal)},
				{"Depth", Number(report.Depth)},
				{"Pressure", Number(report.Pressure)},
			};
			out.Items.push_back(std::move(row));
		}
		call.ReturnValue(out);
	}

	void SkinContactGetContactors(ScriptCall &call) {
		const ecs::Store &store = call.World();
		std::vector<ecs::Entity> contactors;
		for (const scene::ContactReport &report : Contacts(call, "GetContactors")) {
			const ecs::Entity contactor(report.Contactor);
			if (store.Alive(contactor)) contactors.push_back(contactor);
		}
		call.ReturnInstances(contactors);
	}

	std::vector<scene::SkinContactTouch> TakeSkinContactTouches(const ecs::Store &store, uint64_t &cursor) {
		std::vector<scene::SkinContactTouch> out;
		const auto *log = store.Resource<scene::SkinContactLog>();
		if (log == nullptr) {
			if (cursor == 0) cursor = 1;
			return out;
		}
		if (cursor == 0) {
			cursor = log->NextSequence;
			return out;
		}
		for (const scene::SkinContactTouch &touch : log->Records) {
			if (touch.Sequence < cursor || !store.Alive(touch.Contact) || !store.Alive(touch.Contactor))
				continue;
			out.push_back(touch);
		}
		cursor = log->NextSequence;
		return out;
	}
}
