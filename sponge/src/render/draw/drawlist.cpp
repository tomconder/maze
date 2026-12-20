#include "render/draw/drawlist.hpp"

#include "gpu/commands.hpp"
#include "render/draw/bitmapfont.hpp"
#include "render/draw/projection2d.hpp"
#include "render/draw/quad.hpp"
#include "render/draw/sprite.hpp"

namespace sponge::render {

DrawList::~DrawList() {
    submit();
}

void DrawList::setProjection2D(const glm::mat4& projection) {
    commands.emplace_back(SetProjection2D{ projection });
}

void DrawList::setSpriteProjection(const glm::mat4& projection) {
    commands.emplace_back(SetSpriteProjection{ projection });
}

void DrawList::quad(const Quad& quad, const glm::vec2& top,
                    const glm::vec2& bottom, const glm::vec4& color,
                    float cornerRadius, float borderWidth,
                    const glm::vec4& borderColor) {
    commands.emplace_back(DrawQuad{ &quad, top, bottom, color, cornerRadius,
                                    borderWidth, borderColor });
}

void DrawList::sprite(const Sprite& sprite, const glm::vec2& position,
                      const glm::vec2& size, std::optional<float> alpha) {
    commands.emplace_back(DrawSprite{ &sprite, position, size, alpha });
}

void DrawList::text(BitmapFont& font, uint32_t size, std::string_view text,
                    const glm::vec2& position, const glm::vec3& color,
                    bool tabularFigures) {
    const size_t offset = textArena.size();
    textArena.append(text);
    commands.emplace_back(DrawText{ &font, size, offset, text.size(), position,
                                    color, tabularFigures });
}

void DrawList::setScissor(int32_t x, int32_t y, int32_t width, int32_t height) {
    commands.emplace_back(SetScissor{ x, y, width, height });
}

void DrawList::disableScissor() {
    commands.emplace_back(DisableScissor{});
}

void DrawList::submit() {
    // Consecutive text commands with one font and size share a font pass.
    BitmapFont* openFont = nullptr;
    uint32_t    openSize = 0;

    const auto closeFontPass = [&] {
        if (openFont != nullptr) {
            openFont->endPass();
            openFont = nullptr;
        }
    };

    for (const auto& command : commands) {
        if (const auto* t = std::get_if<DrawText>(&command)) {
            if (openFont != t->font || openSize != t->size) {
                closeFontPass();
                openFont = t->font;
                openSize = t->size;
                openFont->beginPass(openSize);
            }
            openFont->render(
                std::string_view(textArena).substr(t->offset, t->length),
                t->position, t->color, t->tabularFigures);
            continue;
        }

        closeFontPass();

        if (const auto* p = std::get_if<SetProjection2D>(&command)) {
            sponge::render::setProjection2D(p->projection);
        } else if (const auto* sp =
                       std::get_if<SetSpriteProjection>(&command)) {
            Sprite::setProjection(sp->projection);
        } else if (const auto* q = std::get_if<DrawQuad>(&command)) {
            q->quad->render(q->top, q->bottom, q->color, q->cornerRadius,
                            q->borderWidth, q->borderColor);
        } else if (const auto* ds = std::get_if<DrawSprite>(&command)) {
            ds->sprite->render(ds->position, ds->size, ds->alpha);
        } else if (const auto* sc = std::get_if<SetScissor>(&command)) {
            gpu::setScissor(sc->x, sc->y, sc->width, sc->height);
        } else {
            gpu::disableScissor();
        }
    }
    closeFontPass();

    commands.clear();
    textArena.clear();
}

}  // namespace sponge::render
