// unitron_tests tiles: dedup_tiles keeps each distinct tile once and finds the cells that are a
// kept tile mirrored (horizontally, vertically, both); cell_of cuts an image into cells.
#include <cstdio>

#include "tiles.hpp"

using namespace unitron;

int test_tiles() {
    int bad = 0;
    auto expect = [&](bool ok, const char* what) {
        if (!ok) std::printf("tiles: %s\n", what), bad++;
    };
    Tile a{};   // an asymmetric tile: a pixel at the top left, another at (1, 2)
    a[0] = 1, a[2 * 8 + 1] = 3;
    auto flip = [](const Tile& t, bool h, bool v) {
        Tile o{};
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < 8; x++) o[size_t(y * 8 + x)] = t[size_t((v ? 7 - y : y) * 8 + (h ? 7 - x : x))];
        return o;
    };
    Tile blank{}, b{};
    b.fill(2);
    // cells: a, a, a mirrored h, v and hv, blank, b, blank
    std::vector<Tile> cells = {a, a, flip(a, true, false), flip(a, false, true), flip(a, true, true), blank, b, blank};
    TileSet s = dedup_tiles(cells);
    expect(s.tiles.size() == 3, "3 distinct tiles (a, blank, b)");
    expect(s.cells.size() == cells.size(), "a map entry per cell");
    if (s.tiles.size() == 3 && s.cells.size() == cells.size()) {
        expect(s.tiles[0] == a && s.tiles[1] == blank && s.tiles[2] == b, "tiles in first-use order");
        expect(s.cells[1].tile == 0 && !s.cells[1].hflip && !s.cells[1].vflip, "a repeated cell reuses its tile");
        expect(s.cells[2].tile == 0 && s.cells[2].hflip && !s.cells[2].vflip, "h mirror");
        expect(s.cells[3].tile == 0 && !s.cells[3].hflip && s.cells[3].vflip, "v mirror");
        expect(s.cells[4].tile == 0 && s.cells[4].hflip && s.cells[4].vflip, "hv mirror");
        expect(s.cells[5].tile == 1 && !s.cells[5].hflip && !s.cells[5].vflip, "a symmetric tile is drawn unflipped");
        expect(s.cells[7].tile == 1, "blank again");
        // every cell drawn from its entry is the cell
        for (size_t i = 0; i < cells.size(); i++) {
            const MapCell& m = s.cells[i];
            expect(flip(s.tiles[size_t(m.tile)], m.hflip, m.vflip) == cells[i], "a cell drawn back");
        }
    }
    // cell_of: a 16 x 8 image of two cells, values masked to 2 bits (index 4q + s -> s)
    Bytes px(16 * 8, 0);
    px[8] = 5;          // cell 1, (0, 0): palette 1 shade 1
    px[7 * 16 + 15] = 3;
    Tile c1 = cell_of(px, 16, 1, 0);
    expect(c1[0] == 1 && c1[63] == 3 && cell_of(px, 16, 0, 0) == blank, "cell_of");
    std::printf("tiles: %s\n", bad ? "FAILED" : "ok");
    return bad ? 1 : 0;
}
