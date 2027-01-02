#pragma once

// arch-waiver public-header: forward client API. Studio Play keeps one of its own.

// Every setting a person may change: its page, its range, its start value, when it applies and
// how it is written. The engine menu, the file, the command line and Studio read this one table.
//
// Who wins: the command line, then the person, then the game. `Options` stays what the client
// runs on, and `Apply` writes the winners into it.
//
// @tier L13 · client

#include <client/Options.hpp>
#include <client/SettingRow.hpp>
#include <client/UpscaleChoices.hpp>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace engine::core {
	class Arguments;
}

namespace client {

	// What only the program that shows the rows knows. A default one refuses nothing.
	//
	// @since v0.29
	struct RowContext {
		// Every upscaler with why this machine cannot run it, from `UpscalerChoicesOf`.
		std::vector<UpscalerChoice> Upscalers;

		// One choice of ray tracing this machine cannot draw.
		struct Refused {
			engine::scene::RayTracingChoice Choice = engine::scene::RayTracingChoice::Game;
			std::string Reason;
		};
		std::vector<Refused> RayTracing;
		// Why the whole ray tracing row is grey, such as a game with a frame of its own.
		std::string RayTracingRefusal;
		// What is really drawn, as the row says it.
		std::string RayTracingDrawn;

		// The pixels the picture is shown in.
		PixelSize Window;

		// The locales the shown world has text in, and the one `System` stands for.
		//@{
		std::vector<std::string> Locales;
		std::string SystemLocale;
		//@}

		// Why this window cannot cover the screen, or empty.
		std::string FullscreenRefusal;
	};

	// A person's settings, and the file they live in.
	//
	// A graphics change is on trial until its picture was shown for 10 seconds. The file says so,
	// and a client that finds such a mark starts with the value from before. A row that is only
	// seen at the next start has its trial there.
	//
	// @threadsafe no, one thread
	// @since v0.29
	class PlayerSettings {
	  public:
		// Reads the file, if the options name one.
		//
		// @param start What the client runs on with nothing chosen: the start values, and for
		//        each row of `PinnedSettings` the value this run was told.
		explicit PlayerSettings(Options start);

		// Writes what still waits. A change on trial stays on trial: see `Leave`.
		~PlayerSettings();

		PlayerSettings(const PlayerSettings &) = delete;
		PlayerSettings &operator=(const PlayerSettings &) = delete;

		// Writes every setting's winning value into the options and touches nothing else there.
		void Apply(Options &options) const;

		// Every row, page by page in the order shown. `Set` refuses by the last context given
		// here.
		std::vector<SettingRow> Rows(RowContext context);

		// Changes one row, or refuses and changes nothing.
		//
		// @param failure Filled on a refusal, which is logged too.
		bool Set(std::string_view id, std::string_view value, std::string &failure);

		// Puts one row back to its start value. That is never on trial: it is what a client with
		// no file starts with.
		bool Reset(std::string_view id, std::string &failure);

		// The winning value as `Set` takes it, or nothing for an id there is no row of.
		std::optional<std::string> Value(std::string_view id) const;

		// Counts the changes of winning values. It starts at 1, so that `ChangedSince(0)` is
		// every row.
		uint64_t Revision() const {
			return Changes;
		}

		// The ids of the rows whose winning value changed after this revision.
		std::vector<std::string_view> ChangedSince(uint64_t revision) const;

		// Once a frame: ends trials and writes the file a moment after the last change.
		//
		// @param nowSeconds   Any clock that only rises.
		// @param pictureShown Whether a picture was presented since the last call.
		void Tick(double nowSeconds, bool pictureShown);

		// The person left by the menu or by closing the window. What was changed is kept when a
		// picture was shown with it: a client that could do both did not hang on it.
		void Leave();

		// Writes what waits, now.
		void Flush();

		// Why the file could not be read or written whole, or empty.
		const std::string &Problem() const {
			return Trouble;
		}

	  private:
		struct Trial {
			// The person's last proved value, or nothing when it was the start value.
			std::optional<std::string> Before;
			// Whether this run or the last one draws with the change. A row that is seen at the
			// next start is not tried until then.
			bool Tried = false;
			// When its first picture was shown.
			std::optional<double> PictureAt = {};
		};
		struct Held {
			// The person's value, which a pinned row keeps too.
			std::optional<std::string> Chosen;
			std::optional<Trial> Trying;
			// Why the row cannot change in this run, or empty.
			std::string Pin;
			uint64_t ChangedAt = 1;
			// Whether the file does not say this yet.
			bool Touched = false;
			// Whether its last change was put back at the start.
			bool PutBack = false;
		};

		void Load();
		void Write();
		void Report(std::string problem);
		void Refresh();
		void Touch(Held &held);
		std::string RefusalOf(size_t index) const;
		bool Refuse(std::string_view id, std::string reason, std::string &failure) const;

		Options Start;
		// The start values with every winner over them.
		Options Now;
		// One for each row of the table.
		std::vector<Held> Settings;
		RowContext Context;
		uint64_t Changes = 1;
		std::optional<double> WriteAt;
		// Whether a write failed. It is tried again after the next change and at the end.
		bool Stuck = false;
		std::string Trouble;
	};

	// Writes one setting into options, by the id and the value of its row.
	//
	// @param error Filled with what there is to choose when the value is none of it.
	// @return `false` then, and the options are as they were.
	bool TakeSetting(Options &options, std::string_view id, std::string_view value, std::string &error);

	// The command line options that only settings have: `--ray-tracing`, `--quality`,
	// `--fullscreen` and `--master-volume`.
	void DeclareSettingOptions(engine::core::Arguments &arguments);

	// Reads them, and pins every setting this run was given by any option, by `--flag` or by the
	// environment.
	//
	// @return `false` when a value is not one, with `error` filled.
	bool ReadSettingOptions(const engine::core::Arguments &arguments, Options &options, std::string &error);
}
