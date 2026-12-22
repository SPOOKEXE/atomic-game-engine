#include <engine/ecs/Store.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/script/ContactSignals.hpp>

#include <algorithm>
#include <array>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace engine::script {
	namespace {
		// Nothing in a world without physics, which is no mistake here.
		const physics::PhysicsWorld *WorkspacePhysics(const ecs::Store &store) {
			if (!physics::HasPhysicsWorld(store)) return nullptr;
			return physics::PhysicsWorldOfRoot(store, ecs::NULL_ENTITY);
		}

		ScriptValue ReportNumber(double number) {
			ScriptValue value{ValueTag::Number};
			value.Number = number;
			return value;
		}

		ScriptValue ReportVector(const core::Vector3 &vector) {
			ScriptValue value{ValueTag::Vector3};
			value.Vector = vector;
			return value;
		}

		ScriptValue ReportText(std::string_view text) {
			ScriptValue value{ValueTag::String};
			value.Text = std::string(text);
			return value;
		}
	}

	core::Name ContactSignalName(physics::ContactReportKind kind) {
		static const std::array<core::Name, physics::CONTACT_REPORT_KIND_COUNT> NAMES = [] {
			std::array<core::Name, physics::CONTACT_REPORT_KIND_COUNT> names;
			for (size_t at = 0; at < names.size(); at++)
				names[at] = core::Name(CONTACT_SIGNALS[at]);
			return names;
		}();
		return NAMES[static_cast<size_t>(kind)];
	}

	SignalKind TouchSignal(physics::ContactReportKind kind) {
		if (kind == physics::ContactReportKind::Began) return SignalKind::Touched;
		if (kind == physics::ContactReportKind::Ended) return SignalKind::TouchEnded;
		return SignalKind::PhysicsContact;
	}

	uint64_t NextContactReport(const ecs::Store &store) {
		const physics::PhysicsWorld *world = WorkspacePhysics(store);
		return world == nullptr ? 0 : world->FirstReport() + world->Reports().size();
	}

	std::vector<physics::ContactReport>
	TakeContactReports(const ecs::Store &store, const SignalTable &signals, uint64_t &cursor) {
		const uint64_t from = cursor;
		cursor = NextContactReport(store);
		if (cursor <= from || (!signals.Any(SignalKind::Touched) && !signals.Any(SignalKind::TouchEnded) &&
							   !signals.Any(SignalKind::PhysicsContact)))
			return {};
		const physics::PhysicsWorld *world = WorkspacePhysics(store);
		const std::span<const physics::ContactReport> reports = world->Reports();
		const uint64_t first = world->FirstReport();
		const size_t skip = from > first ? static_cast<size_t>(from - first) : 0;
		std::vector<physics::ContactReport> taken{
			reports.begin() + static_cast<std::ptrdiff_t>(skip), reports.end()
		};
		for (physics::ContactReport &report : taken) {
			report.A = scene::CollisionPartOf(store, report.A);
			report.B = scene::CollisionPartOf(store, report.B);
		}
		return taken;
	}

	ScriptValue ContactReportPayload(const physics::ContactReport &report) {
		ScriptValue record{ValueTag::Map};
		const auto add = [&record](const char *name, ScriptValue value) {
			record.Entries.emplace_back(name, std::move(value));
		};
		add("Overlap", ScriptValue{report.Overlap ? ValueTag::True : ValueTag::False});
		record.Entries.back().second.Boolean = report.Overlap;
		add("Material0", ReportText(report.MaterialA.IsValid() ? report.MaterialA.Text() : ""));
		add("Material1", ReportText(report.MaterialB.IsValid() ? report.MaterialB.Text() : ""));
		if (report.Kind == physics::ContactReportKind::Ended) return record;
		add("Position", ReportVector(report.Point));
		add("Normal", ReportVector(report.Normal));
		add("RelativeVelocity", ReportVector(report.RelativeVelocity));
		add("NormalImpulse", ReportNumber(report.NormalImpulse));
		add("TangentImpulse", ReportNumber(report.TangentImpulse));
		return record;
	}
}
