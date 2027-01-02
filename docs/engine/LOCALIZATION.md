# Localization

How a label ends up in the reader's language.

## The parts

| Part | Where |
|---|---|
| The words | `LocalizationTable` instances, as CSV in `Value` |
| Whose language | `LocalizationService.LocaleId` on each client |
| What a label asks for | `LocalizationKey`, or its own `Text` |
| What a script asks for | a `Translator` |

A label is translated when it is laid out and drawn. Its `Text` never changes,
so switching the language is one property write and the next frame shows it.

## Tables

A table counts when it is under `ReplicatedStorage` or `LocalizationService`,
at any depth. When two hold the same message, `LocalizationService` wins, and
inside one service the last table wins. A table that does not parse is left out
with one warning that gives the line. The others still count.

```csv
Key,Source,Context,Example,fr,pt-BR
shop.title,Shop,Title of the shop screen,,Boutique,Loja
,Play,Main menu,,Jouer,Jogar
```

`Source` is the text as written in the table's `SourceLocaleId`, `en` unless it
is set. A row needs a key or a source. `Context` and `Example` are notes for
whoever translates it. The older form with the columns `locale,key,text` is read
too.

A table holds at most 16384 rows, 64 locales and 4 MiB. A key is at most 256
bytes and a text 4096.

## Labels

- A label with a `LocalizationKey` shows that message.
- A label without one is looked up by its `Text`. `AutoLocalize = false` on it,
  or on anything above it, turns that off.
- A `TextBox` is never looked up by its text, because somebody typed it.
- `RootLocalizationTable` on a `ScreenGui`, or any other GUI object, names a
  table that is read first for everything below it. The table may be anywhere.

A message that is missing in `fr-CA` is looked for in `fr`, then in the source
locale. With nothing found, the label shows its `Text`.

## Messages with arguments

```
{name}                                  text, a number or a date
{count, number}                         1,234.5
{count, number, integer}                1,235
{share, number, percent}                12%
{day, date}                             12/31/2026
{count, plural, =0 {none} one {# coin} other {# coins}}
{who, select, pet {It} other {They}}
```

Plural names are `zero`, `one`, `two`, `few`, `many` and `other`, by each
language's own rules. Numbers, dates and plurals follow the locale of the text
that is shown: a message that fell back to English formats its number in English.

A label takes up to eight arguments:

```lua
label.LocalizationKey = "shop.coins"
label:SetLocalizedNumberArgument("count", 3)
```

## Scripts

```lua
local LocalizationService = game:GetService("LocalizationService")

-- The client: the player's language, and a menu that changes it.
print(LocalizationService.LocaleId, LocalizationService.SystemLocaleId)
LocalizationService.LocaleId = "fr"
LocalizationService:GetPropertyChangedSignal("LocaleId"):Connect(refresh)

-- Either side: words for one player.
local translator = LocalizationService:GetTranslatorForPlayerAsync(player)
translator:FormatByKey("shop.coins", { count = 3 })
translator:Translate(nil, "Play")
```

- `LocaleId` is the client's own. Only a `LocalScript` changes it.
  `SystemLocaleId` is what the operating system asked for.
- `Player.LocaleId` is that player's language, for the server and that player.
  It is empty until their client has said it, and other clients never see it.
- The two `Async` methods answer at once. `GetTranslatorForLocaleAsync("de")`
  gives a translator for any locale.
- `FormatByKey` raises when no table has the key. `Translate` gives the text
  back when no table has it.

A table is edited with `GetEntries`, `SetEntries`, `SetEntry`, `SetEntryValue`,
`SetEntryKey`, `RemoveEntry`, `RemoveEntryValue` and `RemoveTargetLocale`:

```lua
words:SetEntry({ Key = "shop.title", Source = "Shop", Values = { fr = "Boutique" } })
```

Each one reads and writes the whole table, so build a big table with one
`SetEntries`. A change that is refused raises and leaves the table as it was.

## The client's language

In order: the language row of the escape menu or a script's write to `LocaleId`,
whichever came last; `--locale fr-CA`; the `client.locale` setting; the operating
system. A locale is written `fr`, `pt-BR` or `zh-Hant-TW`; `pt_br` is accepted
and stored as `pt-BR`.

A client tells its server on join and after every change. The server checks the
text and applies it to the player that connection owns. Nothing else a client
sends names a player.

## Studio

Windows, Engine, Localization opens the active world's tables as a grid of
messages by locales. Empty cells are red, and each locale's heading counts what
is translated. Every edit is one undo step.

- Capture label text adds a row for each label the table does not have yet, and for the
  display names and categories in the project's [input action maps](INPUT_ACTIONS.md).
- Import CSV replaces the table. Export CSV writes it.
- Preview sets the language of the focused viewport. In Play it is that client's
  language, so a script that changes it moves the picker too.
- Mark missing puts brackets around a message with no translation.

## Right to left

A label whose `TextDirection` is `Auto` reads right to left when its translation
is in a language that does, even when the text starts with a number. The layout
is not mirrored: positions and alignment stay as authored.

## Fonts

A label draws with one of the four packaged faces, which cover Latin, Greek and
Cyrillic text. A translation in another script, such as Arabic or Chinese, is
looked up, formatted and ordered, but its glyphs show as missing. Studio's grid
has the same faces and shows `?`. The stored text is unchanged.

## Example

`Localization.luau` is a shop in five languages with a button that switches them.
