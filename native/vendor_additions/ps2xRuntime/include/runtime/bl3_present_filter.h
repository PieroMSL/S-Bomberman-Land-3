#pragma once

#include "raylib.h"
#include "rlgl.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iostream>

// Optional picture filter of the window: a soft sharpening limited by the neighbouring colours (no halos) and
// slightly more vivid colours. It only changes how the finished frame is drawn, on the GPU; the game never sees it.
// BL3_PRESENT_FILTER=0 starts with it off and F9 switches it while playing.
class Bl3PresentFilter
{
public:
    void load()
    {
        static const char *fragment = R"(#version 330
in vec2 fragTexCoord;
in vec4 fragColor;
uniform sampler2D texture0;
uniform vec4 colDiffuse;
uniform vec2 texel;
out vec4 finalColor;
void main()
{
    vec3 c = texture(texture0, fragTexCoord).rgb;
    vec3 n = texture(texture0, fragTexCoord - vec2(0.0, texel.y)).rgb;
    vec3 s = texture(texture0, fragTexCoord + vec2(0.0, texel.y)).rgb;
    vec3 w = texture(texture0, fragTexCoord - vec2(texel.x, 0.0)).rgb;
    vec3 e = texture(texture0, fragTexCoord + vec2(texel.x, 0.0)).rgb;
    vec3 low = min(c, min(min(n, s), min(w, e)));
    vec3 high = max(c, max(max(n, s), max(w, e)));
    vec3 sharp = clamp(c + (c - (n + s + w + e) * 0.25) * 0.8, low, high);
    float grey = dot(sharp, vec3(0.299, 0.587, 0.114));
    float saturation = max(sharp.r, max(sharp.g, sharp.b)) - min(sharp.r, min(sharp.g, sharp.b));
    vec3 vivid = mix(vec3(grey), sharp, 1.0 + 0.22 * (1.0 - saturation));
    finalColor = vec4(clamp(vivid, 0.0, 1.0), 1.0) * colDiffuse * fragColor;
}
)";
        const char *option = std::getenv("BL3_PRESENT_FILTER");
        m_enabled = option == nullptr || std::strcmp(option, "0") != 0;
        m_shader = LoadShaderFromMemory(nullptr, fragment);
        m_texel = GetShaderLocation(m_shader, "texel");
        // raylib falls back to its default shader when the driver rejects the code.
        m_ready = m_shader.id != 0u && m_shader.id != rlGetShaderIdDefault() && m_texel >= 0;
        if (!m_ready)
            std::cerr << "[present-filter] not available, showing the plain picture" << std::endl;
    }

    void unload()
    {
        if (m_ready)
            UnloadShader(m_shader);
        m_ready = false;
    }

    bool ready() const { return m_ready; }
    void toggle() { m_enabled = !m_enabled; }

    void pollKey()
    {
        const bool down = IsKeyDown(KEY_F9); // the edge is tracked here: events are polled several times per frame
        if (down && !m_keyDown)
            toggle();
        m_keyDown = down;
    }

    void draw(const Texture2D &texture, const Rectangle &source, const Rectangle &target) const
    {
        const bool active = m_ready && m_enabled;
        if (active)
        {
            // One step is a pixel of the picture, or of the window when the picture has more detail than the window.
            const float texel[2] = {std::max(1.0f, source.width / target.width) / static_cast<float>(texture.width),
                                    std::max(1.0f, source.height / target.height) / static_cast<float>(texture.height)};
            SetShaderValue(m_shader, m_texel, texel, SHADER_UNIFORM_VEC2);
            BeginShaderMode(m_shader);
        }
        DrawTexturePro(texture, source, target, Vector2{0.0f, 0.0f}, 0.0f, WHITE);
        if (active)
            EndShaderMode();
    }

private:
    Shader m_shader{};
    int m_texel = -1;
    bool m_ready = false;
    bool m_enabled = true;
    bool m_keyDown = false;
};

// --test-filter: compiles the filter in a hidden window, checks flat colour and an edge, and measures its GPU cost.
inline int bl3TestPresentFilter()
{
    SetTraceLogLevel(LOG_WARNING);
    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(320, 240, "filter test");
    Bl3PresentFilter filter;
    filter.load();
    Image picture = GenImageColor(1280, 896, Color{128, 128, 128, 255});
    ImageDrawRectangle(&picture, 640, 0, 640, 896, Color{160, 80, 80, 255});
    Texture2D texture = LoadTextureFromImage(picture);
    SetTextureFilter(texture, TEXTURE_FILTER_BILINEAR);
    RenderTexture2D output = LoadRenderTexture(1920, 1080);
    const Rectangle source{0.0f, 0.0f, 1280.0f, 896.0f};
    const Rectangle target{240.0f, 0.0f, 1440.0f, 1080.0f};
    const auto run = [&](int count) {
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < count; ++i)
        {
            BeginTextureMode(output);
            filter.draw(texture, source, target);
            EndTextureMode();
        }
        Image result = LoadImageFromTexture(output.texture); // waits for the GPU
        const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
        UnloadImage(result);
        return us;
    };
    const auto pixel = [&](int x) {
        run(1);
        Image result = LoadImageFromTexture(output.texture);
        const Color colour = GetImageColor(result, x, 540);
        UnloadImage(result);
        return colour;
    };
    const Color grey = pixel(500), red = pixel(1400);
    const auto cost = [&] { run(200); return (run(4200) - run(200)) / 4000.0; };
    const double filtered = cost();
    filter.toggle();
    const Color plain = pixel(1400);
    const double unfiltered = cost();
    const bool ok = filter.ready() && std::abs(grey.r - 128) <= 1 && std::abs(grey.g - 128) <= 1 &&
                    std::abs(grey.b - 128) <= 1 && red.r > plain.r && red.g < plain.g && std::abs(plain.r - 160) <= 1;
    std::cout << "filter " << (ok ? "ok" : "FAILED") << " grey=" << int(grey.r) << ',' << int(grey.g) << ',' << int(grey.b)
              << " red=" << int(red.r) << ',' << int(red.g) << ',' << int(red.b) << " plain=" << int(plain.r) << ','
              << int(plain.g) << ',' << int(plain.b) << " gpu_us filtered=" << filtered << " plain=" << unfiltered << std::endl;
    UnloadRenderTexture(output);
    UnloadTexture(texture);
    UnloadImage(picture);
    filter.unload();
    CloseWindow();
    return ok ? 0 : 1;
}
