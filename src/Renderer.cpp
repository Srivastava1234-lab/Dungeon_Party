#include "Renderer.h"
#include "Match.h"
#include "imgui.h"
#include <algorithm>
#include <cstdint>
#include <vector>
#include <cstdio>
#include <iostream>

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

bool LoadTextureFromFile(const char* filename, GLuint* out_texture, int* out_width, int* out_height)
{
    int image_width = 0;
    int image_height = 0;
    unsigned char* image_data = stbi_load(filename, &image_width, &image_height, NULL, 4);
    if (image_data == NULL)
    {
        std::cerr << "Failed to load image '" << filename << "'. Reason: " << stbi_failure_reason() << "\n";
        return false;
    }

    GLuint image_texture;
    glGenTextures(1, &image_texture);
    glBindTexture(GL_TEXTURE_2D, image_texture);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

#if defined(GL_UNPACK_ROW_LENGTH) && !defined(__EMSCRIPTEN__)
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
#endif
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, image_width, image_height, 0, GL_RGBA, GL_UNSIGNED_BYTE, image_data);
    stbi_image_free(image_data);

    *out_texture = image_texture;
    *out_width = image_width;
    *out_height = image_height;

    return true;
}

bool DecodeSprite(const char* filename, SpriteImage& out, int maxHeight)
{
    int w = 0, h = 0;
    unsigned char* data = stbi_load(filename, &w, &h, NULL, 4);
    if (data == NULL) return false;
    int minX = w, minY = h, maxX = -1, maxY = -1;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (data[(static_cast<std::size_t>(y) * w + x) * 4 + 3] > 16) {
                minX = std::min(minX, x); maxX = std::max(maxX, x);
                minY = std::min(minY, y); maxY = std::max(maxY, y);
            }
    if (maxX < minX) { minX = 0; minY = 0; maxX = w - 1; maxY = h - 1; } // fully transparent: keep it all
    const int cw = maxX - minX + 1, ch = maxY - minY + 1;
    // Shrink by a whole factor (box average): the original frames would need well over 1 GB of video memory.
    const int f = std::max(1, (ch + maxHeight - 1) / maxHeight);
    const int sw = std::max(1, cw / f), sh = std::max(1, ch / f);
    out.rgba.assign(static_cast<std::size_t>(sw) * sh * 4, 0);
    for (int y = 0; y < sh; ++y)
        for (int x = 0; x < sw; ++x) {
            unsigned sum[4] = {0, 0, 0, 0};
            for (int dy = 0; dy < f; ++dy)
                for (int dx = 0; dx < f; ++dx) {
                    const unsigned char* p = data + ((static_cast<std::size_t>(minY + y * f + dy)) * w + (minX + x * f + dx)) * 4;
                    for (int k = 0; k < 4; ++k) sum[k] += p[k];
                }
            unsigned char* q = &out.rgba[(static_cast<std::size_t>(y) * sw + x) * 4];
            for (int k = 0; k < 4; ++k) q[k] = static_cast<unsigned char>(sum[k] / (f * f));
        }
    stbi_image_free(data);
    out.texW = sw;
    out.texH = sh;
    Sprite& g = out.geometry;
    g.x = g.refX = static_cast<float>(minX);
    g.y = g.refY = static_cast<float>(minY);
    g.w = g.refW = static_cast<float>(cw);
    g.h = g.refH = static_cast<float>(ch);
    return true;
}

Sprite UploadSprite(const SpriteImage& image)
{
    Sprite sprite = image.geometry;
    glGenTextures(1, &sprite.tex);
    glBindTexture(GL_TEXTURE_2D, sprite.tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
#if defined(GL_UNPACK_ROW_LENGTH) && !defined(__EMSCRIPTEN__)
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
#endif
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, image.texW, image.texH, 0, GL_RGBA, GL_UNSIGNED_BYTE, image.rgba.data());
    return sprite;
}

bool drawCharacter(const Character& c, float scale, bool highlighted)
{
    const float width = 240.0f * scale, barWidth = 220.0f * scale;
    // "character" is the ID inside the caller's PushID scope, so two "Goblin"s don't merge into one widget.
    if (highlighted) ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(255, 220, 90, 255));
    ImGui::BeginChild("character", ImVec2(width, 100.0f + 260.0f * scale), highlighted, ImGuiWindowFlags_NoScrollbar);

    ImGui::TextUnformatted(c.name.c_str());

    char text[32];
    snprintf(text, sizeof(text), "%d / %d", c.health, c.maxHealth);
    ImGui::ProgressBar(c.maxHealth > 0 ? (float)c.health / c.maxHealth : 0.0f, ImVec2(barWidth, 0), text);

    if (c.maxMana > 0) {
        char manaText[32];
        snprintf(manaText, sizeof(manaText), "%d / %d", c.mana, c.maxMana);
        ImGui::ProgressBar((float)c.mana / c.maxMana, ImVec2(barWidth, 0), manaText);
    }

    ImGui::Spacing();
    if (c.buffTurns > 0) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddCircleFilled(ImVec2(p.x + 10, p.y + 10), 10, IM_COL32(230, 170, 40, 255));
        draw->AddTriangleFilled(ImVec2(p.x + 10, p.y + 3), ImVec2(p.x + 4, p.y + 11),
                                ImVec2(p.x + 16, p.y + 11), IM_COL32(30, 30, 30, 255));
        ImGui::Dummy(ImVec2(24, 20));
        ImGui::SameLine();
        ImGui::Text("%d turns", c.buffTurns);
    }

    if (c.sprite != nullptr && c.sprite->tex != 0)
    {
        // Fit the figure box (not the whole canvas) into the slot, standing on its bottom edge.
        const Sprite& s = *c.sprite;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float bw = barWidth, bh = 260 * scale;
        const float k = std::min(bw / s.refW, bh / s.refH);
        const float originX = p.x + bw * 0.5f - (s.refX + s.refW * 0.5f) * k; // canvas (0,0) on screen
        const float originY = p.y + bh - (s.refY + s.refH) * k;
        const float x0 = originX + s.x * k, y0 = originY + s.y * k;
        // Flames and swings may reach outside the panel, but not outside the battlefield.
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const bool overflow = c.clipMaxX > c.clipMinX;
        if (overflow) draw->PushClipRect(ImVec2(c.clipMinX, c.clipMinY), ImVec2(c.clipMaxX, c.clipMaxY), false);
        draw->AddImage((ImTextureID)(intptr_t)s.tex, ImVec2(x0, y0), ImVec2(x0 + s.w * k, y0 + s.h * k));
        if (overflow) draw->PopClipRect();
        ImGui::Dummy(ImVec2(bw, bh));
    }
    else if (c.textureID != 0)
    {
        ImGui::Image((ImTextureID)(intptr_t)c.textureID, ImVec2(barWidth, 260 * scale));
    }
    else
    {
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + barWidth, p.y + 260 * scale), IM_COL32(90, 90, 90, 255));
        ImGui::Dummy(ImVec2(barWidth, 260 * scale));
    }

    ImGui::EndChild();
    if (highlighted) ImGui::PopStyleColor();
    return ImGui::IsItemClicked();
}

bool drawCard (const CardView& c, bool playable, bool selected)
{
    ImGui::BeginDisabled(!playable);

    if (selected)
        ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(255, 220, 90, 255));

    // "card" is the ID inside the caller's PushID scope, so two cards with the same name stay separate.
    const float height = c.textureID ? 175.0f : 110.0f;
    ImGui::BeginChild("card", ImVec2(130, height), true, ImGuiWindowFlags_NoScrollbar);

    if (c.textureID)
        ImGui::Image((ImTextureID)(intptr_t)c.textureID, ImVec2(112, 70));

    ImGui::TextWrapped("%s", c.name.c_str());
    ImGui::Text("Cost: %d", c.manaCost);

    if (!c.effectText.empty()) {
        ImGui::TextWrapped("%s", c.effectText.c_str());
    } else {
        switch (c.effect)
        {
            case HeroEffect::ATTACK:   ImGui::Text("Deal %d damage", c.value);    break;
            case HeroEffect::SPELL:    ImGui::Text("Spell: %d damage", c.value);  break;
            case HeroEffect::FIREBALL: ImGui::Text("Fireball: %d", c.value);      break;
            case HeroEffect::HEAL:     ImGui::Text("+%d HP", c.value);            break;
            case HeroEffect::BUFF: ImGui::Text("+%d damage", c.value); break;
            case HeroEffect::SHIELD:   ImGui::Text("Shield %d", c.value);         break;
            default:                   ImGui::Text("Effect %d", c.value);         break;
        }
    }

    ImGui::EndChild();

    bool clicked = ImGui::IsItemClicked();
    if (selected)
        ImGui::PopStyleColor();

    ImGui::EndDisabled();
    return clicked;
}

void drawTurnIndicator(const Match& match)
{
    ImGui::Text("Active Turn / Round: %d", match.getRound());
}