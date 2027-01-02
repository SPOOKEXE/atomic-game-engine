#pragma once

// Filesystem-facing wrapper around the testable bake pipeline. Unknown files are
// copied by default, and baked names replace source extensions deterministically.

#include <engine/assets/AssetKind.hpp>
#include <engine/assets/ContentPolicy.hpp>
#include <engine/assets/DeliveryProfile.hpp>
#include <engine/bake/ImportNote.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace engine::assets {
	struct LocalPaths;
}

namespace engine::bake {
	class ImporterRegistry;
}

namespace assetc {

	// The shorter side `Settings::MapShrink` never goes below. Under it a map has
	// little left to save.
	//
	// @since v0.28
	inline constexpr uint32_t SMALLEST_SHRUNK_MAP = 256;

	// What to bake, and how.
	//
	// @since v0.9
	struct Settings {
		// Where finished cooks are kept between runs. Empty cooks everything.
		//
		// A source is cooked again only when its bytes, a file it read, or a
		// setting that reaches its output has changed. Safe to delete.
		//
		// @since v0.28
		std::filesystem::path Cache;

		// The readers to use. Null is the built-in table; a tool with a format of
		// its own copies that table, adds a row and points here.
		//
		// @since v0.28
		const engine::bake::ImporterRegistry *Importers = nullptr;

		// The machines to write extra copies of each texture and level of detail
		// for, named by `assets::VariantName`. Empty writes plain assets only.
		//
		// @since v0.28
		std::vector<engine::assets::DeliveryProfile> Profiles;

		// The largest texture side a phone is given. Zero keeps the plain size.
		//
		// @since v0.28
		uint32_t MobileTexture = 1024;

		// Whether each model also writes the levels of detail an automatic
		// `LODAuto` asks for, so a client downloads them instead of building.
		//
		// @since v0.28
		bool MeshLods = false;

		// Asked before each source, and once more when all are done. Answering
		// false stops the run there: nothing half written, `Report::Cancelled`
		// set. Called on the thread that runs `Bake`.
		//
		// @since v0.28
		std::function<bool(size_t done, size_t total, std::string_view source)> Progress;

		// What a person calls a source, for the work log. Unset uses the path
		// relative to `Input`, which in an imported store is a hash.
		//
		// @since v0.28
		std::function<std::string(std::string_view source)> Called;

		// Empty selects the sole authored image graph output.
		std::string ImageGraphOutput;

		// grug keeps nodes and inputs in .aimagegraph. source pixels stay exact.
		bool LiveImageGraphs = false;

		// The directory of source art to walk, recursively.
		std::filesystem::path Input;

		// Where the baked tree goes. Created if it is not there.
		//
		// **Empty means nothing is written and every row carries its bytes
		// instead** - see `Baked::Payload`. That is one branch at the point of
		// emission rather than a second entry point, because everything that
		// makes a bake *correct* is in the walk above it: a model's texture
		// references are rewritten through `BakedName`, a texture is resized
		// against its decoded dimensions, a material's colour map is rewritten
		// the same way. A separate in-memory baker would be a second place to
		// spell all of that, and the one that drifted would be the one nothing
		// published from.
		std::filesystem::path Output;

		// The size, in metres, every imported model's longest axis is scaled
		// to. Zero leaves models at whatever scale they were authored in.
		//
		// Nonzero default avoids mixing format-specific unit scales.
		float ModelSize = 4.0f;

		// The largest texture dimension to keep. Anything wider or taller is
		// box-filtered down, preserving its aspect ratio. Zero keeps every
		// texture at its authored size.
		//
		uint32_t MaximumTexture = 2048;

		// How many times smaller each side of a material's number maps is kept: 1,
		// 2 or 4. Number maps are normal, roughness, occlusion, height, metalness
		// and packed ones. The card stretches them over the colour map while it
		// draws, so nothing else has to know.
		//
		// Colour, emissive and scatter maps keep their size, as does a map that
		// would fall under `SMALLEST_SHRUNK_MAP`. So does a picture no `.mat` names, and
		// every map of a `.mat` that says `whole_maps = true`.
		//
		// @since v0.28
		uint32_t MapShrink = 1;

		// The frame rate to stamp on every imported flipbook, overriding what
		// the source said. Zero keeps what the source said.
		//
		// **An override and not a default**, which is why zero means "leave it
		// alone" rather than "use twelve": a fixed-delay GIF states its rate, so the common case needs
		// nothing said here. This exists for the case where the source is wrong
		// - an exporter that wrote 100ms on every frame of something drawn at
		// 24fps, which is a thing exporters do - and for re-timing an animation
		// without re-exporting it.
		//
		// It applies to every flipbook in the run, because `assetc` bakes a
		// tree and has no per-file switches. Re-timing one animation means
		// baking it on its own.
		//
		// @since v0.10
		float FlipbookFps = 0.0f;

		// Marks every ordinary image this run imports as one static flipbook atlas.
		// All three fields are supplied together: a grid without its populated-cell
		// count or rate is not an animation contract a runtime can safely play.
		// Zeroes leave image metadata to the source, which is how GIF baking keeps
		// its own frame facts.
		//
		// @since v0.24
		//@{
		uint8_t FlipbookSide = 0;
		uint16_t FlipbookFrames = 0;
		//@}

		// Finds the source that a reference in a model or a material means, when
		// the tree alone cannot say: a texture, or an OBJ's material library.
		//
		// **Because a flattened store destroys the relationship a model file
		// relies on.** A `.pmx` names its sheets the way it was authored -
		// `tex/体.png`, relative to the folder the model sat in - and that works
		// perfectly while the bake walks an art tree with the `tex/` folder still
		// beside the model. `engine::assets::ImportFile` renames every file to
		// `<hash><extension>` in one flat directory, so after an import the
		// model is `<hash>.pmx`, the sheet is a different `<hash>.png`, and
		// nothing in the folder records that the two belong together.
		//
		// The lexical join then produced `tex/体.atex` - a name no manifest
		// carries, written into the mesh without a word. Every PMX character in
		// this repository's own store baked and published with dangling sheet
		// references, and the symptom was models that arrive, draw, and are
		// untextured: the mesh is right, the geometry is right, and the one
		// string joining it to its pixels points at nothing.
		//
		// **The import log is the only surviving link**, so the resolver lives
		// with whoever owns the log rather than here - `engine::assets::StoreTextureResolver`
		// builds one. This module stays ignorant of `mono.cdn`, which the tier
		// check would refuse anyway.
		//
		// Unset means "the tree is the truth", which is what a plain
		// `assetc --input ART` run wants and what every bake did before v0.10.
		//
		// @param model     The model being baked, relative to `Input`.
		// @param reference The texture as the model spelled it.
		// @param out       Set to the *source* name, relative to `Input` - not
		//        the baked one. `BakedName` is applied by the caller so the
		//        naming rule stays in one place.
		// @return `false` to fall back to resolving against the tree.
		// @since v0.10
		std::function<bool(std::string_view model, std::string_view reference, std::string &out)>
			ResolveTexture;

		// Whether to build every baked texture's mip chain.
		//
		// **On by default, because the cost is a third of a texture's bytes and
		// the alternative is visible from the first frame.** A 2048 sheet drawn
		// across forty pixels without levels samples one texel in fifty and
		// shimmers as the camera moves - which reads as a renderer bug rather
		// than as missing content.
		//
		// Off is for a bake whose output is going somewhere that builds its own
		// levels, and for measuring what the chain costs.
		//
		// @since v0.14
		bool Mipmaps = true;

		// Whether to copy files the baker does not understand.
		//
		// The output tree is also the publisher's input.
		bool CopyUnknown = true;

		// Bake only these sources, as paths relative to `Input`.
		//
		// **For the editor, which bakes what somebody just picked.** A studio
		// showing the raw folder has to turn one file into something a runtime
		// reads *now* - re-walking a store of six thousand assets to do it would
		// take minutes, and a picker that hung for minutes is one nobody uses.
		//
		// **A filter on the existing walk rather than a second entry point**,
		// because everything that makes a bake correct is in that walk: a
		// material's colour map is rewritten through `BakedName`, a model's
		// textures likewise, and a second path would be a second chance to
		// spell that rule differently. What it costs is a directory scan to find
		// one file, which is microseconds against decoding it.
		//
		// Empty bakes the whole tree, which is what every other caller wants.
		//
		// @since v0.10
		std::vector<std::string> Only;

		// Which content forms this run will touch at all.
		//
		// **The decoder door, and it is the earliest one there is.** A refused
		// source is not decoded, not copied and not written, so a deployment
		// that has turned SVG off never runs the rasteriser - which is what
		// makes the flag a statement about a parser rather than about a
		// picture.
		//
		// **Defaulted from the process's own settings rather than to "allow
		// everything"**, so the callers who bake - `assetc`, `contentimport`
		// and the studio's two raw-asset paths - are gated by one line here
		// rather than by three they each have to remember. A caller wanting a
		// different one assigns it; a program that never declared the flags
		// gets everything, which is what `ContentPolicy::FromFlags` guarantees
		// and what this engine did before they existed.
		//
		// @since v0.15
		engine::assets::ContentPolicy Content =
			engine::assets::ContentPolicy::Process(engine::assets::ContentVerb::Handle);
	};

	// One finding: the file, the object in it, and why.
	//
	// @since v0.28
	struct Note {
		engine::bake::ImportSeverity Severity = engine::bake::ImportSeverity::Error;
		std::string File;
		// The mesh, material, key or layer, as the source spells it. Empty when
		// it is about the whole file.
		std::string Node;
		std::string Reason;

		bool operator==(const Note &) const = default;
	};

	// `error: models/a.glb: Body: the texture is missing`
	std::string Describe(const Note &note);

	// One asset a source became. A source's own asset is its last row, after
	// the textures and materials it needs.
	//
	// @since v0.9
	struct Baked {
		// Where it came from, relative to the input directory.
		std::string Source;

		// What was written, relative to the output directory.
		std::string Output;

		// What it is.
		engine::assets::AssetKind Kind = engine::assets::AssetKind::Unknown;

		// How many bytes the asset holds.
		uint64_t Bytes = 0;

		// Which machine it is for. `Output` carries the variant's full name.
		//
		// @since v0.28
		engine::assets::DeliveryProfile Profile = engine::assets::DeliveryProfile::Base;

		// Whether this run wrote its file, rather than finding it already right.
		//
		// @since v0.28
		bool Written = false;

		// Empty when it baked, and why not when it did not.
		//
		// File failures remain rows; run-start failures use `failure`.
		std::string Failure;

		// What was baked, when `Settings::Output` is empty.
		//
		// **For a caller that wants the asset and not a file.** The editor's
		// raw folders are the case: a person points at their art directory and
		// expects to see it in the viewport, and writing a baked copy beside it
		// - or into somebody's content store - is a side effect they did not
		// ask for and would have to clean up. Kept here rather than returned
		// separately so a row still says what it is, what it weighs and why it
		// failed, in one place.
		//
		// Empty on a run with an output directory: the bytes are the file, and
		// holding a second copy of a two-hundred-megabyte tree in memory to say
		// so would be a bake that runs out of memory on success.
		//
		// @since v0.14
		std::vector<std::byte> Payload;
	};

	// What a whole run did.
	//
	// @since v0.9
	struct Report {
		// One row per asset the run produced, failures included - a row carries
		// its own failure so a caller can name what did not bake rather than
		// subtract two counts.
		std::vector<Baked> Assets;

		// Every finding in source order, warnings included. Each failed row has
		// at least one error here.
		//
		// @since v0.28
		std::vector<Note> Notes;

		// How many rows carry a failure.
		size_t Failures = 0;

		// Counts of work, which is how an incremental run is judged.
		//
		// @since v0.28
		//@{
		// Sources decoded and converted by this run.
		size_t Cooked = 0;
		// Sources answered from `Settings::Cache`.
		size_t Reused = 0;
		// Output files written, and output files that already held those bytes.
		size_t Written = 0;
		size_t Unchanged = 0;
		// Output files of an earlier run that no source gives any more. Only a
		// whole run with a cache removes any, and never a file it did not write
		// or one that was changed since.
		size_t Removed = 0;
		//@}

		// `Settings::Progress` stopped the run.
		//
		// @since v0.28
		bool Cancelled = false;

		// Source and output totals for completed rows.
		//@{
		uint64_t SourceBytes = 0;
		uint64_t OutputBytes = 0;
		//@}

		// How many model texture references named something that is not in the
		// input tree.
		//
		// **Counted rather than left to the log**, because this is the failure
		// that produces a model which loads, draws, and is silently untextured -
		// and a warning per submesh in a run of two thousand assets is a line
		// nobody scrolls back to. A non-zero number here is the one thing that
		// says "this bake produced references that cannot resolve", and
		// `contentimport` reports it beside the failure count.
		//
		// @since v0.10
		size_t DanglingTextures = 0;

		// How many sources `Settings::Content` refused.
		//
		// **Counted apart from `Failures`, because a refusal is not one.** A
		// caller that treats any failure as a broken bake must not be broken by
		// a deployment deciding it does not want GIFs - but a run that silently
		// produced fewer assets than its input holds is exactly the mystery the
		// whole settings layer exists to end, so the number is reported and each
		// refused source keeps a row saying why.
		//
		// @since v0.15
		size_t Refused = 0;
	};

	// The baked name for a source path.
	//
	// Exported because the texture rewriting depends on it being the same
	// function in both places: a model reports `tex/skin.png` and the baked
	// texture is whatever this returns for it. Two spellings of the rule is a
	// model whose textures resolve to nothing.
	//
	// @param path A path relative to the input directory, with any separators.
	// @return The output path with forward slashes, or the input unchanged when
	//         it is not something this bakes.
	std::string BakedName(std::string_view path);

	// The name of a texture, material or level a model gives besides itself:
	// `characters/fox.glb` and `Body` give `characters/fox.Body.amat`.
	//
	// @param model     The model's source path.
	// @param part      What the source calls it. A path keeps its last part, and
	//                  anything a file name cannot hold becomes `_`.
	// @param extension With its dot.
	// @since v0.28
	std::string ModelPartName(std::string_view model, std::string_view part, std::string_view extension);

	// A report as JSON, for a build machine: the counts, every asset and every
	// note, in source order. The same run gives the same text.
	//
	// @since v0.28
	std::string ReportJson(const Report &report);

	// Gives each finding of a cook of `paths.Raw` the path its file was imported
	// from. The store calls every file by its hash, which tells an author nothing.
	//
	// @since v0.28
	void NameImportedFiles(Report &report, const engine::assets::LocalPaths &paths);

	// Writes every finding to the log at its own level.
	//
	// @since v0.28
	void LogNotes(const Report &report);

	// Bakes one tree into another.
	//
	// @param settings What to bake and how.
	// @param failure  Set when the run could not start at all - a missing input
	//                 directory, an output that cannot be created. A file that
	//                 failed on its own is a row in the report instead.
	// @return What happened, one row per source file.
	Report Bake(const Settings &settings, std::string &failure);
}
