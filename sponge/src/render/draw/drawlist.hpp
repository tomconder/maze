#pragma once

#include <glm/glm.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace sponge::render {

class BitmapFont;
class Quad;
class Sprite;

// Records 2D draw commands and runs them in order. Submits when it goes out of
// scope, or earlier with submit(). The Quad, Sprite and BitmapFont objects
// must outlive the list. It is the only way to draw them.
class DrawList {
public:
    DrawList() = default;
    ~DrawList();

    DrawList(const DrawList&)            = delete;
    DrawList& operator=(const DrawList&) = delete;

    void setProjection2D(const glm::mat4& projection);
    void setSpriteProjection(const glm::mat4& projection);

    void quad(const Quad& quad, const glm::vec2& top, const glm::vec2& bottom,
              const glm::vec4& color, float cornerRadius = 0.0F,
              float            borderWidth = 0.0F,
              const glm::vec4& borderColor = glm::vec4(0.0F));
    void sprite(const Sprite& sprite, const glm::vec2& position,
                const glm::vec2& size, std::optional<float> alpha = {});
    void text(BitmapFont& font, uint32_t size, std::string_view text,
              const glm::vec2& position, const glm::vec3& color,
              bool tabularFigures = false);

    void setScissor(int32_t x, int32_t y, int32_t width, int32_t height);
    void disableScissor();

    void submit();

private:
    struct SetProjection2D {
        glm::mat4 projection;
    };
    struct SetSpriteProjection {
        glm::mat4 projection;
    };
    struct DrawQuad {
        const Quad* quad;
        glm::vec2   top;
        glm::vec2   bottom;
        glm::vec4   color;
        float       cornerRadius;
        float       borderWidth;
        glm::vec4   borderColor;
    };
    struct DrawSprite {
        const Sprite*        sprite;
        glm::vec2            position;
        glm::vec2            size;
        std::optional<float> alpha;
    };
    struct DrawText {
        BitmapFont* font;
        uint32_t    size;
        size_t      offset;  // into textArena
        size_t      length;
        glm::vec2   position;
        glm::vec3   color;
        bool        tabularFigures;
    };
    struct SetScissor {
        int32_t x, y, width, height;
    };
    struct DisableScissor {};

    using Command =
        std::variant<SetProjection2D, SetSpriteProjection, DrawQuad, DrawSprite,
                     DrawText, SetScissor, DisableScissor>;

    std::vector<Command> commands;
    std::string          textArena;
};

}  // namespace sponge::render
