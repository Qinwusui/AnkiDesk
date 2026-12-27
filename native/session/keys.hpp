#pragma once
#include <array>
#include <cstdint>
namespace ad::input {
// USB HID keyboard page, Apple virtual key and Windows Set 1 scan code.
// The ninth Windows bit selects an E0-prefixed key. Zero is a real Apple key.
struct KeyMap {
    unsigned hid, apple, scan;
};
inline constexpr KeyMap keymap[] = {
    {4, 0, 0x1e},     {5, 11, 0x30},     {6, 8, 0x2e},     {7, 2, 0x20},      {8, 14, 0x12},
    {9, 3, 0x21},     {10, 5, 0x22},     {11, 4, 0x23},    {12, 34, 0x17},    {13, 38, 0x24},
    {14, 40, 0x25},   {15, 37, 0x26},    {16, 46, 0x32},   {17, 45, 0x31},    {18, 31, 0x18},
    {19, 35, 0x19},   {20, 12, 0x10},    {21, 15, 0x13},   {22, 1, 0x1f},     {23, 17, 0x14},
    {24, 32, 0x16},   {25, 9, 0x2f},     {26, 13, 0x11},   {27, 7, 0x2d},     {28, 16, 0x15},
    {29, 6, 0x2c},    {30, 18, 2},       {31, 19, 3},      {32, 20, 4},       {33, 21, 5},
    {34, 23, 6},      {35, 22, 7},       {36, 26, 8},      {37, 28, 9},       {38, 25, 10},
    {39, 29, 11},     {40, 36, 0x1c},    {41, 53, 1},      {42, 51, 0x0e},    {43, 48, 0x0f},
    {44, 49, 0x39},   {45, 27, 0x0c},    {46, 24, 0x0d},   {47, 33, 0x1a},    {48, 30, 0x1b},
    {49, 42, 0x2b},   {51, 41, 0x27},    {52, 39, 0x28},   {53, 50, 0x29},    {54, 43, 0x33},
    {55, 47, 0x34},   {56, 44, 0x35},    {58, 122, 0x3b},  {59, 120, 0x3c},   {60, 99, 0x3d},
    {61, 118, 0x3e},  {62, 96, 0x3f},    {63, 97, 0x40},   {64, 98, 0x41},    {65, 100, 0x42},
    {66, 101, 0x43},  {67, 109, 0x44},   {68, 103, 0x57},  {69, 111, 0x58},   {73, 114, 0x152},
    {74, 115, 0x147}, {75, 116, 0x149},  {76, 117, 0x153}, {77, 119, 0x14f},  {78, 121, 0x151},
    {79, 124, 0x14d}, {80, 123, 0x14b},  {81, 125, 0x150}, {82, 126, 0x148},  {84, 75, 0x135},
    {85, 67, 0x37},   {86, 78, 0x4a},    {87, 69, 0x4e},   {88, 76, 0x11c},   {89, 83, 0x4f},
    {90, 84, 0x50},   {91, 85, 0x51},    {92, 86, 0x4b},   {93, 87, 0x4c},    {94, 88, 0x4d},
    {95, 89, 0x47},   {96, 91, 0x48},    {97, 92, 0x49},   {98, 82, 0x52},    {99, 65, 0x53},
    {0xe0, 59, 0x1d}, {0xe1, 56, 0x2a},  {0xe2, 58, 0x38}, {0xe3, 55, 0x15b}, {0xe4, 62, 0x11d},
    {0xe5, 60, 0x36}, {0xe6, 61, 0x138}, {0xe7, 54, 0x15c}};
inline const KeyMap *nativeKey(unsigned usage) {
    for (const auto &k : keymap)
        if (k.hid == usage)
            return &k;
    return nullptr;
}
inline unsigned appleUsage(unsigned key) {
    for (const auto &k : keymap)
        if (k.apple == key)
            return k.hid;
    return 0;
}
inline unsigned winUsage(unsigned scan) {
    for (const auto &k : keymap)
        if (k.scan == scan)
            return k.hid;
    return 0;
}
} // namespace ad::input
