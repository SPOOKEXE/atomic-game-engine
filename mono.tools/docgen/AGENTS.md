# mono.tools/docgen - module invariants

Builds the C++ API pages from the plain `//` comments in public headers. For writing comments, read
[`docs/CODE_DOCUMENTING.md`](../../docs/CODE_DOCUMENTING.md).

Every other page of the site comes from `scripts/docs-site`, described at the end. `just docs` runs both, and
`just docs-check` fails on a malformed comment, a dangling link or an undocumented public entity.

## The filter

Doxygen reads only marked comments, so the filter rewrites them on the way in. The sources on disk never change.

- The line count must not change. Doxygen numbers source links from the filtered text, so one extra line puts every
  link one line out on a page that still looks right. `@file` is therefore written over the blank line beside the
  opening comment. The first case in `tests/Filter.cpp` holds this. Do not weaken it.
- A comment after code becomes `///<`. Plain `///` would attach it to the next member.
- A placeholder-shaped `<word>` is escaped, because Doxygen drops it as an HTML tag. Literal HTML in a comment is
  therefore not supported. Includes, template arguments and comparisons are left alone.
- Wire it with `FILTER_PATTERNS = *.hpp=...`, never `INPUT_FILTER`. The main page is Markdown, and C++ rules would
  rewrite the `//` in a URL.

## The C++ pages

- Only `include/` is documented. `src/` and `app/` are private and do not belong on an API page.
- The output is `docs/site/cpp/` in the build folder. Nothing here may touch the rest of `docs/site/`.
- The HTML header is generated on each run by the installed Doxygen. A checked-in one breaks on another version.
- Doxygen is not a build prerequisite. Without it the `docs` target still exists and says how to install it.

## `docs-check` needs two passes

`EXTRACT_ALL = YES` silently disables `WARN_IF_UNDOCUMENTED`. The page pass needs the first, and the coverage pass needs
the second. `Doxyfile.check.in` is the same configuration with that switched. Do not fold it into `Doxyfile.in`: the
log goes clean and checks nothing.

## The site generator, `scripts/docs-site`

| File | What it does |
|---|---|
| `api.py` | Joins the API dump, `docs/api/properties.json` and `docs/api/*.toml`, and lists what has no text |
| `history.py` | Finds the release each name came with, from the dumps in the release tags |
| `markdown.py` | Markdown to HTML: links between files become links between pages, names in code become links |
| `reference.py` | The pages of classes, types, enums, libraries and changes |
| `build.py` | The sidebar, the module pages, the search list and the output folder |
| `theme/` | The style and the script of the sidebar and the search |

- The dump puts the methods of every class on `Instance`. The TOML file that lists a member claims it for the class it
  works on, and a member that no file claims is a problem.
- A property's text is its C++ `ecs::PropertyDoc`. The TOML has it only for Studio's own classes, which are not in that
  table.
- `members.new` can be a list, with one text for each overload.
- `docs/api/properties.json` comes from `just components`. Never edit it.
- A page must work from a `file://` folder. Data is in script files, and nothing calls `fetch`.
- `--check` fails on every gap. A normal build prints the gaps and still writes the site.
