# unitron assets

A game's ROM data as files people can edit (PNG sheets, palette text, raw binaries) and back. A
manifest (JSON) says what each piece of data is: where it sits in the ROM, its format, and its
file. The files are made from the user's own ROM, so a project can publish the manifest and its
code without any of the game's bytes, and anyone with the ROM gets the same files.

```
unitron assets extract --manifest M --rom ROM [--root DIR] [--force] [--only PATH]...
unitron assets restore --manifest M --rom ROM [--root DIR] PATH...
unitron assets encode  --manifest M [--root DIR] --out FILE.cpp|FILE.bin [--depfile FILE.d] [--namespace NS] [--include HEADER]
unitron assets check   --manifest M --rom ROM [--root DIR]
unitron assets missing --manifest M [--root DIR]
unitron assets prune   --manifest M --rom ROM [--root DIR]
unitron assets formats
```

Paths in the manifest are relative to `--root` (default: the current directory).

- `extract` decodes every asset whose file is missing. It never overwrites a file that exists,
  so edits are safe: a build can run it every time. `--only PATH` (repeatable) limits it to the
  files at PATH or under the folder PATH; with `--force` as well it rewrites them.
- `restore PATH...` puts the original of each file (or every file under each folder) back:
  `extract --force --only PATH...`.
- `encode` turns the files back into the bytes the game reads. `--out FILE.bin` writes the span
  of the ROM the assets cover with each asset's bytes in place (0xFF elsewhere). `--out
  FILE.cpp` writes C++ for a program that embeds the assets (below). `--depfile` writes a make
  dependency file naming every file the encode read. With `.bin` every asset must fit the room it
  had in the ROM (its slot), since each goes back there. The C++ output takes an asset of any
  size: the program that embeds it places the assets itself (each chunk records its encoded size
  and its slot), so an edit may grow a picture or a sample.
- `check` is the round trip: decode every asset, encode the result (in memory) and compare with
  the ROM. With `--root` it also encodes the files there and lists the ones that differ from
  the ROM (the edited ones). Exit status 1 when the round trip fails.
- `missing` exits 1 when a file is missing (a build's quick test), else 0.
- `prune` deletes the files of the manifest's `moved` entries (below) that are still the
  original, and lists the ones it keeps because they differ.
- `formats` lists the formats this program knows.

Decoding reads the ROM only after checking it is the one the manifest names (its size and SHA-1).

## The manifest

```json
{
 "rom": {"sha1": "…", "base": "0x200000", "size": "0x100000", "name": "My Game"},
 "assets": [
  {"name": "TitlePal", "address": "0x2A0000", "size": 16, "format": "palette", "path": "assets/title.pal"},
  {"name": "TitleMap", "address": "0x2A0010", "size": 362, "format": "map", "path": "assets/title.map"},
  {"name": "TitleTiles", "address": "0x2A017A", "size": 2048, "format": "tiles",
   "path": "assets/title.png", "palette": ["TitlePal", "TitlePal+8"], "layout": {"map": "TitleMap"}}
 ],
 "moved": [
  {"name": "OldTable", "path": "assets/old.bin", "address": "0x2B0000", "size": 64, "to": "src/data/table.cpp"}
 ]
}
```

Numbers are JSON numbers or strings (`"0x2A0000"`). `rom`: all optional; `base` is the ROM's
first address (default 0x200000), `size` its size in bytes, `name` names it in messages.

Every asset has `name`, `address`, `size` (its slot: the room it has), `format` and `path`
(unless its format has no file of its own). Also:

| Key | Meaning |
|---|---|
| `aliases` | other names for the asset, for references |
| `section`, `source` | where it is in the disassembly (kept for tools; unitron doesn't read them) |
| `palette` | the colours of its PNG, in order: `"grey"` (white, light grey, dark grey, black), a ROM palette (`"Name"`, `"Name+0xOFF"` or `"0xADDR"`: four 0x0BGR words there), or `{"rgb": ["#RRGGBB", ...]}`. None: grey. Each palette is four PNG colours, so palette n of a sheet is colours 4n-4n+3 |
| `width`, `height` | a plain sheet: tiles per row (default: 16, or fewer when there are fewer tiles) and rows |
| `layout` | how the tiles are placed in the PNG (below) |
| `from` | the input files of a format that has several |

A format can read keys of its own from the entry (`count16`, `map_format` below).

A reference to another asset (`"TitlePal+8"`) uses any asset's name or alias.

**Layouts.** Without `layout`, a sheet's tiles are in rows. `{"map": "TitleMap"}` places them as
the tile map asset TitleMap shows them (as `unitron gfx topng --map`): tile n where the map first
uses character code n+1, with that map entry's palette when the asset has more than one, and the
tiles the map never uses in rows below. `{"pos": [[x, y], ...], "width": W, "height": H}` gives
each tile's cell; `"tile_palettes": [p, ...]` gives each tile's palette. A laid-out PNG records
its layout in a `unitron-layout` text chunk, and encoding reads the tiles back from those cells,
so a PNG can be redrawn but its cells not moved.

**Moved.** An asset whose data a project now keeps elsewhere (for example as a table in its
code): its old file, the bytes it had in the ROM, and where the data is now (`to`). `extract`
lists such files that still exist; `prune` deletes them while they are unchanged.

## Archives

A ROM often keeps related items in an archive: a table of offsets, then the items. Make each item
an asset of its own (a picture is a PNG, a sample a WAV), never the archive as one blob, and keep
the offset table out of the assets: a table of numbers only holds while every item keeps its size.
The program that embeds the assets places them (above) and rebuilds the table from where it put
them, as a data table of label differences (`docs/data.md`, `at:` values: `Item03-Archive.end`).
An edited item may then grow or shrink and the table, and everything placed after it, follow.

A picture codec that rebuilds a picture's tiles and map from an edited image cuts it into cells
and keeps each distinct tile once with `dedup_tiles` (`src/tiles.hpp`): a cell equal to a kept
tile, or to that tile mirrored, reuses it with the flip bits a K2GE map entry has.

## Formats

unitron has the formats of the hardware. A program that links unitron adds the game's own
(below).

| Format | File | Bytes in the ROM |
|---|---|---|
| `bin` | the bytes as they are | the whole slot |
| `map` | the bytes as they are; encoding checks they are a whole tile map | a tile map: `map_format` `wh8` (width byte, height byte, then u16 entries; the default) or `raw` (entries only, `map_width` to a row) |
| `palette` | text: one palette per line, four colours `0x0BGR` separated by commas; `;` starts a comment | u16 0x0BGR words (K2GE palette RAM) |
| `tiles` | an indexed PNG sheet (PNG colour index & 3 is the pixel) | 2bpp tiles (16 bytes each, as the K2GE's character RAM) filling the slot; `"count16": true`: a little-endian u16 tile count first, and as many tiles as the slot holds |

A PNG may be saved by any editor at any palette bit depth, but must stay indexed (colour type 3):
the pixel values are the palette indices, not the colours.

## A program with its own formats

A game's own formats (its compression, its music) belong to that game's project, not to unitron.
Such a project builds a small program of its own on unitron's library, adds its codecs, and gets
the same commands:

```cmake
add_subdirectory(path/to/unitron unitron EXCLUDE_FROM_ALL)   # or FetchContent
add_executable(game_assets tools/assets.cpp)
target_link_libraries(game_assets PRIVATE unitron::core)
```

```cpp
#include "assets.hpp"
using namespace unitron::assets;

int main(int argc, char** argv) {
    Registry reg = Registry::builtin();
    Codec sheet;   // a u16 count and the compressed tiles
    sheet.decode = [](const Asset& a, const RomView& rom) {
        Bytes d = rom.of(a);
        return sheet_png(a, rom, my_decompress(d, 2, size_t(d[0] | d[1] << 8) * 16));
    };
    sheet.encode = [](const Asset& a, const Manifest&, const FileReader& read) {
        Bytes t = sheet_tiles(read(a.path), a.path, -1, true);
        Bytes out = {uint8_t(t.size() / 16), uint8_t(t.size() / 16 >> 8)};
        Bytes z = my_compress(t);
        out.insert(out.end(), z.begin(), z.end());
        return out;
    };
    reg.add("sheet", sheet);
    return cli(std::vector<std::string>(argv + 1, argv + argc), reg, {"game_assets", "make restore-assets FILE="});
}
```

A `Codec` has `decode` (the asset's file from its ROM bytes; leave it unset for a format with no
file of its own), `encode` (the bytes from its file; `encode --out FILE.bin` checks they fit the slot) and,
optionally, `inputs` (the files encode reads, default `{path}`). `Registry::add` replaces a
format of the same name, built-in or not. `Registry::add_layout(KEY, reader)` adds a layout kind:
`{"KEY": "Asset"}` lays a sheet out by the `TileMap` the reader makes from that asset's bytes.
The helpers codecs use are in `src/assets.hpp`: `sheet_png` and `sheet_tiles` (2bpp tiles to and
from a sheet PNG, with the asset's palettes and layout), `indexed_png` (any indexed image),
`png_colors`, `pal_text`/`pal_parse`, `color_word`, and unitron's `tiles.hpp` (with
`cell_of` and `dedup_tiles`) and `png.hpp`.
`CliOptions` names the program in messages and says how the user restores a file.

**C++ output.** `encode --out FILE.cpp` writes the encoded bytes as an array and a table of
chunks, `{"Name", address, offset, size, slot}`, one per asset, returned by
`AssetImage embedded_assets()` in namespace NS (`--namespace`, default `assets`). The program
defines `AssetChunk`, `AssetImage`, `u8` and `std::span` in a header it names with `--include`:

```cpp
struct AssetChunk { const char* name; u32 addr; u32 offset, size; u32 slot; };
struct AssetImage { std::span<const u8> bytes; std::span<const AssetChunk> chunks; };
```

The file is rewritten only when its contents change, so the program relinks only then.
