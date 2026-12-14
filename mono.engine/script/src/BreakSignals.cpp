#include <engine/ecs/Store.hpp>
#include <engine/physics/BreakReport.hpp>
#include <engine/physics/Joints.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/script/BreakSignals.hpp>
#include <engine/script/Signals.hpp>

#include <string>

namespace engine::script {
	namespace {
		void Add(ScriptValue &record, const char *name, double number) {
			ScriptValue value{ValueTag::Number};
			value.Number = number;
			record.Entries.emplace_back(name, std::move(value));
		}

		void Add(ScriptValue &record, const char *name, const core::Vector3 &vector) {
			ScriptValue value{ValueTag::Vector3};
			value.Vector = vector;
			record.Entries.emplace_back(name, std::move(value));
		}

		BreakNews News(const physics::BreakReport &report) {
			const bool struck = report.Kind == physics::BreakReportKind::Impact;
			BreakNews news;
			news.Signal = core::Name(BREAK_SIGNALS[struck ? 0 : 1]);
			news.Record.Tag = ValueTag::Map;
			news.Instances[0] = {"Part", report.Part};
			Add(news.Record, "Tick", static_cast<double>(report.Tick));
			if (!struck) {
				Add(news.Record, "Force", report.Force);
				Add(news.Record, "Seconds", report.Seconds);
				return news;
			}
			news.Instances[1] = {"Other", report.Other};
			Add(news.Record, "Position", report.Point);
			Add(news.Record, "Direction", report.Normal);
			Add(news.Record, "Impulse", report.Impulse);
			Add(news.Record, "Speed", report.Speed);
			Add(news.Record, "Energy", report.Energy);
			return news;
		}

		BreakNews News(const physics::JointBreak &joint) {
			BreakNews news;
			news.Signal = core::Name(BREAK_SIGNALS[2]);
			news.Record.Tag = ValueTag::Map;
			news.Instances = {
				{{"Constraint", joint.Constraint}, {"Part0", joint.Part0}, {"Part1", joint.Part1}}
			};
			Add(news.Record, "Tick", static_cast<double>(joint.Tick));
			Add(news.Record, "Force", joint.Force);
			Add(news.Record, "Torque", joint.Torque);
			return news;
		}
	}

	std::vector<BreakNews>
	TakeBreakNews(const ecs::Store &store, const SignalTable &signals, BreakNewsCursor &cursor) {
		std::vector<BreakNews> news;
		if (!physics::HasPhysicsWorld(store)) return news;
		if (cursor.Tick != store.Time().Tick) cursor = {store.Time().Tick, 0, 0};
		const auto reports = physics::BreakReports(store);
		const auto joints = physics::JointBreaks(store);
		if (signals.Any(SignalKind::PhysicsContact)) {
			for (size_t at = cursor.Reports; at < reports.size(); at++)
				news.push_back(News(reports[at]));
			for (size_t at = cursor.Joints; at < joints.size(); at++)
				news.push_back(News(joints[at]));
		}
		cursor.Reports = reports.size();
		cursor.Joints = joints.size();
		return news;
	}
}
