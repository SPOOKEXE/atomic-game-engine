#include "Json.hpp"

#include <engine/inputactions/KnownDevices.hpp>
#include <engine/inputactions/Profile.hpp>

#include <charconv>
#include <utility>

namespace engine::inputactions {

	using namespace json;

	namespace {
		// Whole numbers of 64 bits as text: a JSON reader elsewhere may keep only 53.
		std::string Digits(uint64_t number) {
			char text[16];
			const auto end = std::to_chars(std::begin(text), std::end(text), number, 16).ptr;
			return {std::begin(text), end};
		}

		void ReadDigits(Fields &fields, const char *name, uint64_t &number, Reporter &report) {
			std::string text;
			fields.Text(name, text, 16);
			if (text.empty()) return;
			const auto read = std::from_chars(text.data(), text.data() + text.size(), number, 16);
			if (read.ec == std::errc() && read.ptr == text.data() + text.size()) return;
			number = 0;
			report.Fail(fields.At(name), "must be a hexadecimal number");
		}
	}

	std::optional<KnownDevices> ParseKnownDevices(std::string_view source, std::vector<MapIssue> &issues) {
		Reporter report(issues);
		const std::optional<Json> root = ReadJson(source, report);
		if (!root) return std::nullopt;
		const auto version = root->is_object() ? root->find("version") : root->end();
		if (!root->is_object() || version == root->end() || !version->is_number_unsigned()) {
			report.Fail("version", "is missing, so this is not a file of known devices");
			return std::nullopt;
		}
		if (version->get<uint64_t>() > KnownDevices::VERSION)
			report.Warn("version", "is newer than this build, which reads what it knows");

		KnownDevices known;
		// Nothing in here is worth losing the rest over.
		std::vector<MapIssue> found;
		Reporter inner(found);
		Fields fields(*root, "", inner);
		(void)fields.Find("version");
		fields.Rows("calibrations", MAXIMUM_PAD_MODELS, [&](const Json &row, size_t index) {
			const std::string where = Indexed("calibrations", index);
			if (!row.is_object()) return inner.Fail(where, "must be an object");
			Fields entry(row, where, inner);
			PadCalibration pad;
			entry.Text("model", pad.Model, MAXIMUM_MODEL_BYTES);
			entry.Text("name", pad.Name);
			entry.Rows("axes", MAXIMUM_JOYSTICK_AXES, [&](const Json &given, size_t at) {
				const std::string place = Indexed(entry.At("axes"), at);
				if (!given.is_object()) return inner.Fail(place, "must be an object");
				Fields axis(given, place, inner);
				AxisCalibration read;
				axis.Text("control", read.Control);
				axis.Number("low", read.Reach.Low);
				axis.Number("rest", read.Reach.Rest);
				axis.Number("high", read.Reach.High);
				axis.RefuseTheRest();
				pad.Axes.push_back(std::move(read));
			});
			entry.RefuseTheRest();
			const size_t axes = pad.Axes.size();
			std::vector<PadCalibration> alone{std::move(pad)};
			ClampCalibrations(alone);
			if (alone.empty() || alone[0].Axes.size() != axes)
				inner.Fail(where, "has an axis that is none, is given twice or barely moves");
			if (!alone.empty()) known.Calibrations.push_back(std::move(alone[0]));
		});
		const size_t rows = known.Calibrations.size();
		ClampCalibrations(known.Calibrations);
		if (known.Calibrations.size() != rows) inner.Fail("calibrations", "names a model twice");
		ReadDigits(fields, "salt", known.Salt, inner);
		fields.Rows("seats", MAXIMUM_PAD_SEATS, [&](const Json &row, size_t index) {
			const std::string where = Indexed("seats", index);
			if (!row.is_object()) return inner.Fail(where, "must be an object");
			Fields entry(row, where, inner);
			PadSeat seat;
			uint32_t player = 1;
			ReadDigits(entry, "fingerprint", seat.Fingerprint, inner);
			entry.Text("model", seat.Model, MAXIMUM_MODEL_BYTES);
			entry.Whole("player", player, 1, static_cast<uint32_t>(MAXIMUM_SLOTS));
			entry.RefuseTheRest();
			seat.Slot = static_cast<uint8_t>(player - 1);
			known.Seats.push_back(std::move(seat));
		});
		const size_t seats = known.Seats.size();
		ClampSeats(known.Seats);
		if (known.Seats.size() != seats) inner.Fail("seats", "has a pad twice, or one that says nothing");
		fields.RefuseTheRest();
		for (MapIssue &issue : found)
			report.Warn(std::move(issue.Where), std::move(issue.Message));
		return known;
	}

	std::string WriteKnownDevices(const KnownDevices &known) {
		Json root = Json::object();
		root["version"] = KnownDevices::VERSION;
		root["calibrations"] = Json::array();
		for (const PadCalibration &pad : known.Calibrations) {
			Json row = Json::object();
			row["model"] = pad.Model;
			if (!pad.Name.empty()) row["name"] = pad.Name;
			row["axes"] = Json::array();
			for (const AxisCalibration &axis : pad.Axes)
				row["axes"].push_back(
					{{"control", axis.Control},
					 {"low", Shortest(axis.Reach.Low)},
					 {"rest", Shortest(axis.Reach.Rest)},
					 {"high", Shortest(axis.Reach.High)}}
				);
			root["calibrations"].push_back(std::move(row));
		}
		if (known.Salt != 0) root["salt"] = Digits(known.Salt);
		root["seats"] = Json::array();
		for (const PadSeat &seat : known.Seats) {
			Json row = Json::object();
			if (seat.Fingerprint != 0) row["fingerprint"] = Digits(seat.Fingerprint);
			if (!seat.Model.empty()) row["model"] = seat.Model;
			row["player"] = seat.Slot + 1;
			root["seats"].push_back(std::move(row));
		}
		return root.dump(2, ' ', false, Json::error_handler_t::replace) + "\n";
	}
}
