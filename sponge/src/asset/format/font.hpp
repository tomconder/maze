#pragma once

#include "asset/format/assetlayout.generated.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <version>

// libstdc++ has <flat_map> from GCC 15.
#ifdef __cpp_lib_flat_map
#include <flat_map>
#else
#include <map>
#endif

// Baked font file (.spnga): the shaping tables and the glyph atlas as a whole
// KTX2 file. Written by the converter, read by BitmapFont. The byte layout is
// defined in Rust (tools/yeschef/format/src/font.rs) and generated into
// assetlayout.generated.hpp.
//
// Shaping is table lookup. The converter shapes with HarfBuzz with ligatures
// and contextual alternates off, and records what it gets: a glyph per
// codepoint, an advance per glyph and a kerning adjustment per glyph pair. It
// then checks that shape() below matches HarfBuzz, so a font that needs more
// than pair kerning fails the bake.
namespace sponge::asset::font {

// Increase when the layout or subpixelPhases changes.
constexpr uint32_t version = layout::FONT_VERSION;

// Horizontal subpixel positions baked per glyph, in 1/4 pixel steps.
constexpr uint32_t subpixelPhases = layout::SUBPIXEL_PHASES;

#ifdef __cpp_lib_flat_map
template <typename Key, typename Value>
using LookupTable = std::flat_map<Key, Value>;
#else
template <typename Key, typename Value>
using LookupTable = std::map<Key, Value>;
#endif

// Atlas placement of one glyph at one size and phase. width and height of 0
// mean nothing to draw.
using Glyph = layout::FontGlyph;

// Advances and kerning are 26.6 fixed point, as HarfBuzz reports them.
struct Size {
    uint32_t             pixels{ 0 };
    float                lineHeight{ 0.F };
    float                ascender{ 0.F };
    std::vector<int32_t> advances;  // per slot
    std::vector<Glyph>   glyphs;    // slot * subpixelPhases + phase
    // (first slot << 16 | second slot) to the change in the first advance.
    LookupTable<uint32_t, int32_t> kerning;
};

// Glyphs are numbered by slot, not by font glyph index. Slot 0 is the
// missing glyph: an unknown codepoint advances by its width and draws
// nothing.
struct Font {
    uint32_t                        slotCount{ 0 };
    LookupTable<char32_t, uint32_t> slots;
    LookupTable<char32_t, uint32_t> tabularSlots;  // with fixed-width digits
    std::vector<Size>               sizes;
};

struct ShapedGlyph {
    uint32_t slot;
    float    xAdvance;  // pixels
};

// atlas is set to the KTX2 file, which points into bytes. On failure, returns
// a Font with no sizes and sets error. error is left alone on success, so pass
// an empty string.
Font read(std::span<const uint8_t> bytes, std::span<const uint8_t>& atlas,
          std::string& error);

// Returns nullptr when the font was not baked at this size.
const Size* sizeOf(const Font& font, uint32_t pixels);

// UTF-8 text to glyphs, replacing the contents of glyphs. tabularFigures
// selects fixed-width digits (OpenType "tnum"). Pass the same vector each call
// so its capacity is reused and per-frame text does not allocate.
void shape(const Font& font, const Size& size, std::string_view text,
           bool tabularFigures, std::vector<ShapedGlyph>& glyphs);

}  // namespace sponge::asset::font
