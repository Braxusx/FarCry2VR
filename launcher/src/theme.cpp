// theme.cpp - see theme.h
#include "theme.h"
#include "imgui_internal.h"
#include <windows.h>
#include <cmath>
#include <cstdio>

namespace theme {
Fonts g_fonts;

static float Rand(unsigned& s) { s = s * 1664525u + 1013904223u; return (s >> 8) * (1.0f / 16777216.0f); }

static const char* FirstFont(const char* const* names, int n) {
    static char path[MAX_PATH];
    char win[MAX_PATH]; GetWindowsDirectoryA(win, MAX_PATH);
    for (int i = 0; i < n; ++i) { snprintf(path, MAX_PATH, "%s\\Fonts\\%s", win, names[i]); if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) return path; }
    return nullptr;
}
void LoadFonts(float s) {
    ImGuiIO& io = ImGui::GetIO(); io.Fonts->Clear();
    static const char* body[] = { "segoeui.ttf", "tahoma.ttf", "arial.ttf" };
    static const char* bold[] = { "seguisb.ttf", "segoeuib.ttf", "tahomabd.ttf", "arialbd.ttf" };
    static const char* stencil[] = { "STENCIL.TTF", "stencil.ttf", "bahnschrift.ttf", "impact.ttf", "arialbd.ttf" };
    static const char* cond[] = { "bahnschrift.ttf", "seguisb.ttf", "arialbd.ttf" };
    const char* fb = FirstFont(body, 3); const char* fbb = FirstFont(bold, 4); const char* fs = FirstFont(stencil, 5); const char* fc = FirstFont(cond, 3);
    ImFontConfig cfg; cfg.OversampleH = 2; cfg.OversampleV = 2;
    static const ImWchar ranges[] = { 0x0020, 0x00FF, 0x2013, 0x2026, 0x2190, 0x2193, 0x2713, 0x2717, 0 };
    auto load = [&](const char* f, float px) { ImFont* r = f ? io.Fonts->AddFontFromFileTTF(f, px * s, &cfg, ranges) : nullptr; return r ? r : io.Fonts->AddFontDefault(); };
    g_fonts.body = load(fb, 16.0f);
    g_fonts.small = load(fb, 13.5f);
    g_fonts.head = load(fc, 17.0f);
    g_fonts.side = load(fc, 19.0f);
    g_fonts.page = load(fs, 30.0f);
    (void)fbb;
    io.FontDefault = g_fonts.body;
}
void ApplyStyle(float s) {
    ImGuiStyle st; ImGui::StyleColorsDark(&st);
    ImVec4* c = st.Colors;
    auto C = [](int r, int g, int b, int a = 255) { return ImVec4(r / 255.f, g / 255.f, b / 255.f, a / 255.f); };
    c[ImGuiCol_Text] = C(232, 220, 196); c[ImGuiCol_TextDisabled] = C(140, 128, 106);
    c[ImGuiCol_WindowBg] = C(0, 0, 0, 0); c[ImGuiCol_ChildBg] = C(0, 0, 0, 0); c[ImGuiCol_PopupBg] = C(34, 26, 20, 248);
    c[ImGuiCol_Border] = C(110, 86, 60, 200); c[ImGuiCol_FrameBg] = C(30, 23, 17, 230); c[ImGuiCol_FrameBgHovered] = C(52, 38, 26, 240); c[ImGuiCol_FrameBgActive] = C(70, 48, 30, 255);
    c[ImGuiCol_CheckMark] = C(226, 150, 60); c[ImGuiCol_SliderGrab] = C(210, 140, 60); c[ImGuiCol_SliderGrabActive] = C(236, 170, 80);
    c[ImGuiCol_Button] = C(48, 38, 28, 235); c[ImGuiCol_ButtonHovered] = C(78, 58, 38, 245); c[ImGuiCol_ButtonActive] = C(100, 70, 40, 255);
    c[ImGuiCol_Header] = C(90, 60, 34, 200); c[ImGuiCol_HeaderHovered] = C(120, 76, 40, 220); c[ImGuiCol_HeaderActive] = C(150, 90, 44, 255);
    c[ImGuiCol_ScrollbarBg] = C(0, 0, 0, 40); c[ImGuiCol_ScrollbarGrab] = C(110, 84, 58, 200); c[ImGuiCol_ScrollbarGrabHovered] = C(140, 104, 66, 220); c[ImGuiCol_ScrollbarGrabActive] = C(170, 120, 70, 255);
    c[ImGuiCol_Separator] = C(110, 86, 60, 160); c[ImGuiCol_ModalWindowDimBg] = C(10, 6, 4, 170);
    st.WindowPadding = ImVec2(24, 20); st.FramePadding = ImVec2(12, 7); st.ItemSpacing = ImVec2(10, 9);
    st.FrameRounding = 2; st.GrabRounding = 2; st.ScrollbarSize = 12; st.WindowBorderSize = 0; st.ChildBorderSize = 0; st.FrameBorderSize = 1; st.PopupRounding = 3;
    st.ScaleAllSizes(s);
    ImGui::GetStyle() = st;
}

// ---------------------------------------------------------------- backdrop
void Backdrop() {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetWindowPos(), sz = ImGui::GetWindowSize();
    float W = sz.x, H = sz.y;
    dl->AddRectFilledMultiColor(p, ImVec2(p.x + W, p.y + H),
        IM_COL32(32, 24, 20, 255), IM_COL32(53, 32, 21, 255),
        IM_COL32(23, 17, 13, 255), IM_COL32(17, 13, 11, 255));
    const float s = H / 700.0f;
    // faint topographic map contours across the page
    for (int c = 0; c < 9; ++c) {
        float base = p.y + H * (0.08f + c * 0.105f), ph = c * 1.7f;
        ImVec2 pts[64];
        for (int i = 0; i < 64; ++i) { float x = i / 63.0f; pts[i] = ImVec2(p.x + x * W, base + std::sin(x * 6.0f + ph) * 14 * s + std::sin(x * 13.0f + ph * 2) * 6 * s); }
        dl->AddPolyline(pts, 64, IM_COL32(210, 170, 120, 14), 0, 1.2f * s);
    }
    // dust specks and a vignette
    unsigned seed = 99;
    for (int i = 0; i < 260; ++i) { ImVec2 q(p.x + Rand(seed) * W, p.y + Rand(seed) * H); dl->AddRectFilled(q, ImVec2(q.x + 1.5f * s, q.y + 1.5f * s), IM_COL32(230, 200, 150, 10 + (int)(Rand(seed) * 18))); }
    float v = 90 * s;
    dl->AddRectFilledMultiColor(p, ImVec2(p.x + v, p.y + H), IM_COL32(0, 0, 0, 120), 0, 0, IM_COL32(0, 0, 0, 120));
    dl->AddRectFilledMultiColor(ImVec2(p.x + W - v, p.y), ImVec2(p.x + W, p.y + H), 0, IM_COL32(0, 0, 0, 120), IM_COL32(0, 0, 0, 120), 0);
}

// ---------------------------------------------------------------- painted tape strip
void PaintStrip(ImVec2 a, ImVec2 b, ImU32 col, unsigned seed) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float h = b.y - a.y, w = b.x - a.x;
    const int N = 24; ImVec2 top[N + 1], bot[N + 1];
    for (int i = 0; i <= N; ++i) {
        float x = a.x + w * i / N;
        top[i] = ImVec2(x, a.y + (Rand(seed) - 0.3f) * h * 0.18f);
        bot[i] = ImVec2(x, b.y - (Rand(seed) - 0.3f) * h * 0.18f);
    }
    // ragged ends
    top[0].x -= h * 0.15f; bot[0].x += h * 0.25f; top[N].x += h * 0.2f; bot[N].x -= h * 0.1f;
    for (int i = 0; i < N; ++i) dl->AddQuadFilled(top[i], top[i + 1], bot[i + 1], bot[i], col);
    // brush texture: thin darker streaks along the stroke
    ImU32 dark = (col & 0x00FFFFFF) | 0x28000000;
    for (int i = 0; i < 6; ++i) { float y = a.y + h * (0.2f + Rand(seed) * 0.6f); float x0 = a.x + w * Rand(seed) * 0.3f, x1 = b.x - w * Rand(seed) * 0.3f; dl->AddLine(ImVec2(x0, y), ImVec2(x1, y), dark, 1.0f); }
}

void ArtworkBanner(ImTextureID texture, float imageAspect, float maxHeight) {
    const float width = ImGui::GetContentRegionAvail().x;
    const float height = ImMin(width * 0.37f, maxHeight);
    if (!texture || width <= 0 || height <= 0) return;

    const ImVec2 top = ImGui::GetCursorScreenPos();
    const ImVec2 bottom(top.x + width, top.y + height);
    const float aspect = width / height;
    const float cropX = ImMin(1.0f, aspect / imageAspect);
    const float cropY = ImMin(1.0f, imageAspect / aspect);
    // Anchor the crop at the top to keep the artwork's logo and face in view.
    const ImVec2 uvMin((1.0f - cropX) * 0.5f, 0);
    const ImVec2 uvMax((1.0f + cropX) * 0.5f, cropY);
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddImage(texture, top, bottom, uvMin, uvMax);
    draw->AddRectFilledMultiColor(ImVec2(top.x, top.y + height * 0.55f), bottom,
        IM_COL32(16, 11, 8, 0), IM_COL32(16, 11, 8, 0),
        IM_COL32(16, 11, 8, 200), IM_COL32(16, 11, 8, 200));
    draw->AddLine(ImVec2(top.x, bottom.y), bottom, IM_COL32(175, 119, 66, 135));
    ImGui::Dummy(ImVec2(width, height));
}

bool SidebarButton(const char* label, bool selected) {
    ImGui::PushFont(g_fonts.side);
    ImVec2 c = ImGui::GetCursorScreenPos(); float w = ImGui::GetContentRegionAvail().x, h = ImGui::GetTextLineHeight() * 1.9f;
    bool pressed = ImGui::InvisibleButton(label, ImVec2(w, h));
    bool hov = ImGui::IsItemHovered();
    if (selected) PaintStrip(c, ImVec2(c.x + w, c.y + h), IM_COL32(214, 180, 128, 235), (unsigned)(uintptr_t)label[0] * 31u + 5u);
    else if (hov) PaintStrip(c, ImVec2(c.x + w, c.y + h), IM_COL32(120, 86, 52, 120), 11u);
    ImGui::GetWindowDrawList()->AddText(ImVec2(c.x + h * 0.4f, c.y + (h - ImGui::GetTextLineHeight()) * 0.5f), selected ? Ink() : Sand(), label);
    ImGui::PopFont();
    return pressed;
}
void PageHeader(const char* title, const char* subtitle) {
    ImGui::PushFont(g_fonts.page); ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(Sand())); ImGui::TextUnformatted(title); ImGui::PopStyleColor(); ImGui::PopFont();
    if (subtitle) { ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(Faded())); ImGui::TextWrapped("%s", subtitle); ImGui::PopStyleColor(); }
    ImGui::Dummy(ImVec2(1, 4));
}
void Section(const char* name) {
    ImGui::Dummy(ImVec2(1, 4));
    ImGui::PushFont(g_fonts.head);
    ImVec2 c = ImGui::GetCursorScreenPos(); float w = ImGui::GetContentRegionAvail().x, h = ImGui::GetTextLineHeight() * 1.55f;
    unsigned seed = 2166136261u; for (const char* q = name; *q; ++q) seed = (seed ^ (unsigned char)*q) * 16777619u;
    PaintStrip(c, ImVec2(c.x + w, c.y + h), IM_COL32(204, 168, 112, 225), seed);
    ImGui::GetWindowDrawList()->AddText(ImVec2(c.x + h * 0.9f, c.y + (h - ImGui::GetTextLineHeight()) * 0.5f), Ink(), name);
    ImGui::Dummy(ImVec2(w, h));
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(1, 2));
}
bool Button(const char* label, bool primary, bool enabled, float width) {
    if (primary) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.62f, 0.28f, 0.09f, 1)); ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.74f, 0.35f, 0.12f, 1));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.84f, 0.42f, 0.15f, 1)); ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.98f, 0.94f, 0.86f, 1));
    }
    ImGui::BeginDisabled(!enabled);
    bool r = ImGui::Button(label, ImVec2(width, ImGui::GetFrameHeight() * 1.15f));
    ImGui::EndDisabled();
    if (primary) ImGui::PopStyleColor(4);
    return r && enabled;
}
bool PlayButton(const char* label, bool enabled, float width, float scale) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 c = ImGui::GetCursorScreenPos(); const float h = 66 * scale, round = 6 * scale;
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton("##play", ImVec2(width, h));
    const bool hov = enabled && ImGui::IsItemHovered(), act = enabled && ImGui::IsItemActive(), focus = enabled && ImGui::IsItemFocused();
    ImGui::EndDisabled();
    const ImU32 top = !enabled ? IM_COL32(78, 62, 48, 255) : act ? IM_COL32(200, 92, 24, 255) : hov ? IM_COL32(248, 146, 58, 255) : IM_COL32(232, 124, 40, 255);
    const ImU32 bottom = !enabled ? IM_COL32(58, 46, 36, 255) : act ? IM_COL32(150, 62, 14, 255) : IM_COL32(176, 78, 20, 255);
    if (enabled) for (int i = 4; i >= 1; --i) { const float d = i * 2.0f * scale; dl->AddRectFilled(ImVec2(c.x - d, c.y - d), ImVec2(c.x + width + d, c.y + h + d), IM_COL32(240, 130, 40, hov ? 20 : 11), round + d); }
    dl->AddRectFilled(c, ImVec2(c.x + width, c.y + h), bottom, round);
    dl->AddRectFilled(c, ImVec2(c.x + width, c.y + h * 0.5f), top, round, ImDrawFlags_RoundCornersTop);
    dl->AddRectFilledMultiColor(ImVec2(c.x, c.y + h * 0.4f), ImVec2(c.x + width, c.y + h * 0.8f), top, top, bottom, bottom);
    if (focus || hov) dl->AddRect(c, ImVec2(c.x + width, c.y + h), IM_COL32(255, 226, 180, hov ? 130 : 90), round, 0, 1.5f * scale);
    ImFont* f = g_fonts.page;
    const ImVec2 t = f->CalcTextSizeA(f->FontSize, FLT_MAX, 0, label);
    const float mark = 30 * scale, x = c.x + (width - t.x - mark) * 0.5f, y = c.y + (h - t.y) * 0.5f;
    const ImU32 ink = enabled ? IM_COL32(255, 246, 230, 255) : IM_COL32(150, 134, 112, 255);
    dl->AddTriangleFilled(ImVec2(x, y + t.y * 0.16f), ImVec2(x, y + t.y * 0.86f), ImVec2(x + 18 * scale, y + t.y * 0.51f), ink);
    if (enabled) dl->AddText(f, f->FontSize, ImVec2(x + mark + 1.5f * scale, y + 1.5f * scale), IM_COL32(60, 24, 6, 150), label);
    dl->AddText(f, f->FontSize, ImVec2(x + mark, y), ink, label);
    if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    return pressed && enabled;
}
bool Checkbox(const char* label, bool* v, const char* help) {
    bool r = ImGui::Checkbox(label, v);
    if (help) { ImGui::Indent(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x); Wrapped(help, Faded()); ImGui::Unindent(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x); }
    return r;
}
void Wrapped(const char* text, ImU32 col) {
    if (col) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(col));
    ImGui::TextWrapped("%s", text);
    if (col) ImGui::PopStyleColor();
}
void Mark(char kind) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float s = ImGui::GetTextLineHeight(); ImVec2 c = ImGui::GetCursorScreenPos(); ImVec2 m(c.x + s * 0.5f, c.y + s * 0.5f); float r = s * 0.32f;
    ImU32 col = kind == '+' ? Good() : kind == '!' ? Warn() : Bad();
    dl->AddQuadFilled(ImVec2(m.x, m.y - r), ImVec2(m.x + r, m.y), ImVec2(m.x, m.y + r), ImVec2(m.x - r, m.y), col);
    ImGui::Dummy(ImVec2(s, s)); ImGui::SameLine();
}
} // namespace theme
