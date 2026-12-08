// Assets: a game's ROM data as editable files and back (docs/assets.md). A manifest (JSON) names
// each asset: where it sits in the ROM, its format, and its file. `extract` decodes the user's
// ROM into the files (never overwriting one), `encode` turns the files back into the bytes the
// game reads, `check` makes the round trip in memory and compares with the ROM, `restore` puts
// originals back. The formats are codecs in a Registry: unitron has the hardware's (bin, palette,
// tiles, map); a program that links unitron_core adds its game's own (compressed graphics, music)
// and runs the same commands with assets::cli().
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "bytes.hpp"
#include "png.hpp"
#include "tiles.hpp"

namespace unitron::assets {

struct Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// One colour source of a PNG: grey (the four greys), a ROM palette ("Name", "Name+0xOFF" or
// "0xADDR": four 0x0BGR words there) or literal "#RRGGBB" colours.
struct PaletteRef {
    enum Kind { Grey, Rom, Rgb } kind = Grey;
    std::string ref;
    std::vector<std::string> rgb;
};

// How a sheet's tiles are placed in its PNG: in rows (None), at given cells (Pos), or as a tile
// map shows them (any other key: "map" is built in, a Registry can add more).
struct Layout {
    std::string kind;              // "" (rows), "pos", or the map kind ("map", ...)
    std::string label;             // the map kind: the asset that holds the map
    int width = 0, height = 0;     // pos: the PNG's size in tiles
    std::vector<std::pair<int64_t, int64_t>> pos;
    std::vector<int64_t> tile_palettes;   // per tile: the palette that colours it (else the map's)
    nlohmann::json json;           // the whole "layout" object
};

struct Asset {
    std::string name, format, path, section, source;
    uint32_t address = 0, size = 0;
    std::vector<std::string> aliases;
    std::vector<PaletteRef> palette;
    int width = 0, height = 0;     // a plain sheet: tiles per row; rows
    Layout layout;
    std::vector<std::string> from; // a codec with several input files
    nlohmann::json json;           // the whole entry: a codec's own keys
};

// A former asset (the manifest's "moved" list): its old file, its bytes in the ROM, and where
// that data lives now (`prune` deletes the old file while it is still the original).
struct Moved {
    std::string name, path, to;
    uint32_t address = 0, size = 0;
};

struct Manifest {
    std::vector<Asset> assets;
    std::vector<Moved> moved;
    std::string rom_sha1, rom_name;     // "rom": {"sha1", "name"} (both optional)
    uint32_t rom_base = 0x200000, rom_size = 0;   // "rom": {"base", "size"}; size 0 = any
    std::map<std::string, size_t> by_name;        // names and aliases
    const Asset* find(const std::string& name) const;
    // "Name", "Name+0xOFF" (any asset name or alias) or "0xADDR" -> address
    uint32_t resolve(const std::string& ref) const;
};

Manifest parse_manifest(const std::string& text, const std::string& what);
Manifest load_manifest(const std::string& path);

class Registry;

// The ROM image as decode sees it (a codec may read other assets' bytes: a palette, a map).
struct RomView {
    const Bytes& rom;
    const Manifest& m;
    const Registry& reg;
    Bytes at(uint32_t addr, uint32_t len) const;
    Bytes of(const Asset& a) const { return at(a.address, a.size); }
};

// Reads an asset file by its manifest path (from disk, or from memory in the round trip).
using FileReader = std::function<Bytes(const std::string& path)>;

struct Codec {
    // The asset's file from its ROM bytes. Unset: the format has no file of its own (its bytes
    // come from other files, `inputs`).
    std::function<Bytes(const Asset&, const RomView&)> decode;
    // The bytes for the ROM from the file(s): a.size when unedited (fewer when the data ends
    // before its slot does); an edit may make them larger, which only `encode --out FILE.bin`
    // refuses (check_size): a program that places the assets itself takes any size.
    std::function<Bytes(const Asset&, const Manifest&, const FileReader&)> encode;
    // The files encode reads (for dependency files). Unset: {a.path}.
    std::function<std::vector<std::string>(const Asset&)> inputs;
};

// A tile map that lays out a sheet: from the bytes of the asset the layout names.
using MapReader = std::function<TileMap(const Asset& sheet, const Asset& map, const Bytes& bytes)>;

class Registry {
public:
    static Registry builtin();   // bin, palette, tiles, map; layout "map"
    void add(const std::string& format, Codec c) { codecs_[format] = std::move(c); }   // replaces
    void add_layout(const std::string& key, MapReader r) { layouts_[key] = std::move(r); }
    const Codec& get(const Asset& a) const;
    const MapReader* layout(const std::string& key) const;
    bool has_file(const Asset& a) const { return bool(get(a).decode); }
    std::vector<std::string> inputs(const Asset& a) const;
    Bytes decode(const Asset& a, const RomView& rom) const { return get(a).decode(a, rom); }
    Bytes encode(const Asset& a, const Manifest& m, const FileReader& read) const;
    std::vector<std::string> formats() const;

private:
    std::map<std::string, Codec> codecs_;
    std::map<std::string, MapReader> layouts_;
};

// ---- helpers for codecs (the built-in ones use them too)

// The colours of an asset's PNG: its palette refs in order (none: the four greys).
std::vector<Rgb> png_colors(const Asset& a, const RomView& rom);
// A sheet PNG of 2bpp tiles (16 bytes each), placed by a.layout (rows: a.width tiles per row,
// default 16), each tile coloured by its palette (4 PNG colours per palette).
Bytes sheet_png(const Asset& a, const RomView& rom, const Bytes& tiles);
// The 2bpp tiles of a sheet PNG: at its unitron-layout positions, else its cells row by row.
// count >= 0: exactly that many; count < 0: all (trim: less the blank cells at the end of a
// plain sheet's last row).
Bytes sheet_tiles(const Bytes& png, const std::string& what, int64_t count, bool trim);
// An indexed PNG of one pixel index per byte, colours as png_colors (padded to the highest index).
Bytes indexed_png(const Asset& a, const RomView& rom, uint32_t w, uint32_t h, const Bytes& pixels);
// .pal text: one palette of four 0x0BGR colours per line; and back.
std::string pal_text(const Asset& a, const Bytes& words);
Bytes pal_parse(const std::string& text, const std::string& what);
// The nearest 0x0BGR word of a colour (4 bits per channel).
unsigned color_word(const Rgb& c);
// Throws when the encoded bytes don't fit the asset's slot (encode --out FILE.bin).
void check_size(const Asset& a, const Bytes& out);
uint32_t number(const nlohmann::json& j, const std::string& what);   // 123 or "0x7B"

// ---- the commands

struct CliOptions {
    std::string prog = "unitron assets";   // in usage and messages
    std::string restore_hint;              // how the user restores a file, e.g. "make restore-assets FILE=" (default: prog restore)
};

// `unitron assets CMD ...` (docs/assets.md): extract, restore, encode, check, missing, prune.
int cli(const std::vector<std::string>& args, const Registry& reg, const CliOptions& opt = {});

}  // namespace unitron::assets
