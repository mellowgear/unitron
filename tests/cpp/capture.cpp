// unitron play capture: the region file, the masked CRC, --rtc and the frame counter's width
// (unitron_tests capture .). The test cartridge (cart.cpp) runs a whole capture.
#include <iostream>
#include <string>
#include <vector>

#include "bmtrace.hpp"
#include "calls.hpp"
#include "capture.hpp"
#include "zlib.hpp"

using namespace unitron;
using namespace unitron::play;

int test_capture() {
    int bad = 0;
    auto check = [&](bool ok, const std::string& what) {
        if (!ok) {
            std::cerr << "capture: " << what << "\n";
            bad++;
        }
    };
    auto rs = parse_regions("# comment\n"
                            "tasks 5282 5841 rep 528A 4 2E 20   # 32 slots\n"
                            "menus 60F0 6221 mask 6123-6126 6128\n");
    check(rs.size() == 2, "two regions");
    check(rs[0].mask.size() == 32, "rep gives 32 ranges");
    check(rs[0].mask.front() == std::make_pair(0x528Au, 0x528Du), "first rep range 528A-528D");
    check(rs[0].mask.back() == std::make_pair(0x581Cu, 0x581Fu), "last rep range 581C-581F");
    check(rs[1].mask.size() == 2 && rs[1].mask[1] == std::make_pair(0x6128u, 0x6128u), "single-address mask");

    std::vector<uint8_t> mem(0x100);
    for (size_t i = 0; i < mem.size(); i++) mem[i] = uint8_t(i * 7 + 3);
    Region r{"r", 0x4010, 0x401F, {{0x4012, 0x4013}}};
    std::vector<uint8_t> want(mem.begin() + 0x10, mem.begin() + 0x20);
    want[2] = want[3] = 0;
    check(region_crc(r, mem.data(), 0x4000) == crc32(want.data(), want.size()), "masked CRC");
    check(crc32(reinterpret_cast<const uint8_t*>("123456789"), 9) == 0xCBF43926u, "CRC-32 check value");

    for (const char* badtext : {"x 10", "x 20 10", "x 10 20 mask 30-40", "x 10 20 rep 10 0 1 1", "x 10 20 what"}) {
        bool threw = false;
        try {
            parse_regions(badtext);
        } catch (std::exception&) {
            threw = true;
        }
        check(threw, std::string("rejects '") + badtext + "'");
    }
    bool threw = false;
    try {
        parse_rtc("9903211200");
    } catch (std::exception&) {
        threw = true;
    }
    check(threw, "rejects a 10-digit --rtc");
    RtcBcd t = parse_rtc("990321123456");
    check(t.year == 0x99 && t.month == 0x03 && t.day == 0x21 && t.hour == 0x12 && t.minute == 0x34 && t.second == 0x56,
          "--rtc to BCD");

    // --counter-width: a byte counter followed by another byte that changes must not look like lag
    check(parse_counter_width("byte") == 1 && parse_counter_width("1") == 1 && parse_counter_width("word") == 2 &&
              parse_counter_width("long") == 4 && parse_counter_width("4") == 4,
          "--counter-width names");
    for (const char* w : {"3", "", "short", "dword"}) {
        bool threw2 = false;
        try {
            parse_counter_width(w);
        } catch (std::exception&) {
            threw2 = true;
        }
        check(threw2, std::string("rejects --counter-width '") + w + "'");
    }
    std::vector<uint8_t> ram = {0x10, 0x00, 0x34, 0x12, 0x78, 0x56};   // at 0x4006
    check(read_counter(ram.data(), 0x4006, 0x4006, 1) == 0x10, "byte counter");
    check(read_counter(ram.data(), 0x4006, 0x4008, 2) == 0x1234, "word counter");
    check(read_counter(ram.data(), 0x4006, 0x4008, 4) == 0x56781234u, "long counter");
    uint32_t prev_long = read_counter(ram.data(), 0x4006, 0x4006, 4), prev_byte = ram[0];
    ram[0] = 0x11;
    ram[1] = 0x01;   // the byte after the counter (a flag) changes in the same tick
    check(!counter_lag(prev_byte, read_counter(ram.data(), 0x4006, 0x4006, 1), 1), "byte counter +1: no lag");
    check(counter_lag(prev_long, read_counter(ram.data(), 0x4006, 0x4006, 4), 4), "the same bytes as a long: lag");
    check(!counter_lag(0xFF, 0x00, 1) && !counter_lag(0xFFFF, 0x0000, 2) && !counter_lag(0xFFFFFFFFu, 0, 4),
          "a counter that wraps moved by 1");
    check(counter_lag(0xFE, 0x00, 1) && counter_lag(5, 7, 4) && !counter_lag(5, 5, 4), "moved by 2 is lag, by 0 is not");
    check(record_fixed_size(1) == 28 && record_fixed_size(2) == 32 && record_fixed_size(3) == 32 && TRACE_VERSION == 3,
          "record sizes by version");

    // --raw: the list, and its bytes left out of the region hashes
    auto rl = parse_raw_list("5D2A-5D2D,574C");
    check(rl.size() == 2 && rl[0] == std::make_pair(0x5D2Au, 0x5D2Du) && rl[1] == std::make_pair(0x574Cu, 0x574Cu), "--raw list");
    for (const char* w : {"", "1,", "5D2D-5D2A", "xyz", "1-2-3"}) {
        bool threw4 = false;
        try {
            parse_raw_list(w);
        } catch (std::exception&) {
            threw4 = true;
        }
        check(threw4, std::string("rejects --raw '") + w + "'");
    }
    std::vector<Region> rr = {{"a", 0x4000, 0x40FF, {}}, {"b", 0x4100, 0x41FF, {{0x4100, 0x4101}}}};
    mask_raw(rr, {{0x40FE, 0x4102}, {0x4300, 0x4300}});
    check(rr[0].mask.size() == 1 && rr[0].mask[0] == std::make_pair(0x40FEu, 0x40FFu) && rr[1].mask.size() == 2 &&
              rr[1].mask[1] == std::make_pair(0x4100u, 0x4102u),
          "--raw ranges masked in the regions they overlap");

    // sparse dumps: --dump-ticks lists, --dump-every, and the dump's version
    auto tl = parse_tick_list("0,60,120-125");
    check(tl.size() == 3 && tl[0] == std::make_pair(0u, 0u) && tl[2] == std::make_pair(120u, 125u), "--dump-ticks list");
    for (const char* w : {"", "1,", ",1", "5-3", "a", "1-2-3", "-4"}) {
        bool threw3 = false;
        try {
            parse_tick_list(w);
        } catch (std::exception&) {
            threw3 = true;
        }
        check(threw3, std::string("rejects --dump-ticks '") + w + "'");
    }
    DumpSelect ds;
    check(!ds.any(), "no dump selected");
    ds.every = 50;
    ds.ranges = {{3, 4}};
    check(ds.any() && ds.want(0) && ds.want(3) && ds.want(4) && !ds.want(5) && ds.want(100) && !ds.want(49), "dump select");
    check(dump_version({}) == 1 && dump_version({7, 8, 9}) == 1 && dump_version({0, 3}) == 2, "dump version");

    // play calls: which open call a stop returns from (recursion: the innermost one above the stack)
    std::vector<PendingCall> pend = {{0, 0x200100, 0x6C00}, {1, 0x200200, 0x6BF0}, {2, 0x200200, 0x6BE0}};
    check(matching_return(pend, 0x200200, 0x6BE4) == 2, "return of the inner recursive call");
    check(matching_return(pend, 0x200200, 0x6BF4) == 1, "return of the outer recursive call");
    check(matching_return(pend, 0x200200, 0x6BE0) == -1, "the stack not back above the entry: no return");
    check(matching_return(pend, 0x200300, 0x6C04) == -1, "another PC: no return");
    check(CALL_FIXED_SIZE == 92, "calls record size");

    // play bmtrace bytes: a version 1 dump (first_tick + i) and a version 2 one (ticks), one byte apart,
    // the difference named by the nearest RAM name
    auto dump = [](int version, const std::string& json, uint8_t poke) {
        Bytes b = {'B', 'M', 'D', 'U', 'M', 'P', 0, uint8_t(version)};
        for (int k = 0; k < 4; k++) b.push_back(uint8_t(json.size() >> (8 * k)));
        b.insert(b.end(), json.begin(), json.end());
        for (int t = 0; t < 2; t++) {
            Bytes mem(0x8000);
            if (poke) mem[0x5DA8 - 0x4000] = poke;
            b.insert(b.end(), mem.begin(), mem.end());
        }
        return b;
    };
    DumpFile d1 = read_bmdump(dump(1, R"({"base":16384,"count":2,"first_tick":7,"run":1})", 0), "d1");
    DumpFile d2 = read_bmdump(dump(2, R"({"base":16384,"count":2,"first_tick":3,"ticks":[3,7],"run":1})", 0x43), "d2");
    check(d1.ticks == std::vector<uint32_t>{7, 8} && d2.ticks == std::vector<uint32_t>{3, 7}, "dump ticks, versions 1 and 2");
    std::map<uint32_t, std::string> names = {{0x5DA7, "wEnemyHP"}};
    std::string out = bmdump_bytes(d2, d1, 7, 0x4000, 0xBFFF, names);
    check(out == "0x5DA8 wEnemyHP+1: A 43 B 00\n1 bytes differ\n", "bmtrace bytes, labelled: " + out);
    check(d1.tick_mem(3) == nullptr && d2.tick_mem(8) == nullptr, "a tick not dumped");
    bool threw4 = false;
    try {
        read_bmdump(dump(2, R"({"base":16384,"count":2,"ticks":[3]})", 0), "bad");
    } catch (std::exception&) {
        threw4 = true;
    }
    check(threw4, "rejects a dump whose ticks do not match its count");
    if (!bad) std::cout << "capture: ok\n";
    return bad ? 1 : 0;
}
