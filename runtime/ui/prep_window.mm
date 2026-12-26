// The shader preparation's window (runtime/nvn/vulkan/device.c prep_run): drawn before the game's Vulkan device exists,
// with SDL's renderer - but in the menu's look (theme.h) and font (Roboto Medium), through a Dear ImGui context of its
// own whose triangles go to SDL_RenderGeometry.
#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>
#include <vector>
#include "imgui.h"
#include "theme.h"
#include "i18n.h"

extern "C" {
#include "../paths.h"
#include "../rt.h"
}

static ImGuiContext *g_pctx;
static SDL_Texture *g_font_tex;
static SDL_Renderer *g_r;
static ImFont *g_body, *g_title;
static bool g_english;  // (a language Roboto has no letters for: Japanese, Korean, Chinese - this small window in English)
static const char *txt(const char *en) { return g_english ? en : tr(en); }

static void prep_init(SDL_Renderer *r) {
    g_r = r;
    const char *lang = i18n_lang();
    g_english = !strcmp(lang, "ja") || !strcmp(lang, "ko") || !strncmp(lang, "zh", 2);
    ImGuiContext *keep = ImGui::GetCurrentContext();
    g_pctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(g_pctx);
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = NULL;
    char font[1024];
    ImFontConfig cfg;
    cfg.OversampleH = 2;
    if (rt_resource("Roboto-Medium.ttf", "third_party/imgui/misc/fonts/Roboto-Medium.ttf", font, sizeof font)) {
        g_body = io.Fonts->AddFontFromFileTTF(font, 19, &cfg);
        g_title = io.Fonts->AddFontFromFileTTF(font, 30, &cfg);
    }
    if (!g_body) g_body = io.Fonts->AddFontDefault();
    if (!g_title) g_title = g_body;
    unsigned char *px;
    int w, h;
    io.Fonts->GetTexDataAsRGBA32(&px, &w, &h);
    g_font_tex = SDL_CreateTexture(r, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
    if (g_font_tex) {
        SDL_UpdateTexture(g_font_tex, NULL, px, w * 4);
        SDL_SetTextureBlendMode(g_font_tex, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(g_font_tex, SDL_SCALEMODE_LINEAR);
    }
    io.Fonts->SetTexID((ImTextureID)(intptr_t)g_font_tex);
    ImGuiStyle &s = ImGui::GetStyle();
    ImGui::StyleColorsDark();
    s.Colors[ImGuiCol_WindowBg] = ImVec4(0, 0, 0, 0);
    s.Colors[ImGuiCol_Text] = kTextV;
    s.WindowBorderSize = 0;
    ImGui::SetCurrentContext(keep);
}

// ImGui's triangles to SDL (colours as floats, indices as ints: SDL_RenderGeometry's)
static void prep_render(ImDrawData *dd) {
    std::vector<SDL_Vertex> v;
    std::vector<int> idx;
    for (int n = 0; n < dd->CmdListsCount; n++) {
        const ImDrawList *l = dd->CmdLists[n];
        v.resize(l->VtxBuffer.Size);
        for (int i = 0; i < l->VtxBuffer.Size; i++) {
            const ImDrawVert &d = l->VtxBuffer[i];
            v[i].position = {d.pos.x, d.pos.y};
            v[i].tex_coord = {d.uv.x, d.uv.y};
            v[i].color = {(d.col & 0xFF) / 255.0f, (d.col >> 8 & 0xFF) / 255.0f, (d.col >> 16 & 0xFF) / 255.0f, (d.col >> 24) / 255.0f};
        }
        for (const ImDrawCmd &c : l->CmdBuffer) {
            if (c.UserCallback) continue;
            SDL_Rect clip = {(int)c.ClipRect.x, (int)c.ClipRect.y, (int)(c.ClipRect.z - c.ClipRect.x), (int)(c.ClipRect.w - c.ClipRect.y)};
            SDL_SetRenderClipRect(g_r, &clip);
            idx.resize(c.ElemCount);
            for (unsigned i = 0; i < c.ElemCount; i++) idx[i] = (int)(c.VtxOffset + l->IdxBuffer[c.IdxOffset + i]);
            SDL_RenderGeometry(g_r, (SDL_Texture *)(intptr_t)c.GetTexID(), v.data(), (int)v.size(), idx.data(), (int)idx.size());
        }
    }
    SDL_SetRenderClipRect(g_r, NULL);
}

extern "C" int work_idle_seconds(float f);
extern "C" void prep_window_draw(SDL_Renderer *r, const char *phase, int done, int total, float sec) {
    if (!g_pctx) prep_init(r);
    ImGuiContext *keep = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(g_pctx);
    ImGuiIO &io = ImGui::GetIO();
    int w = 0, h = 0;
    SDL_GetCurrentRenderOutputSize(r, &w, &h);
    io.DisplaySize = ImVec2((float)w, (float)h);
    io.DeltaTime = 1.0f / 20;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("##prep", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    float pad = 26;
    ImGui::SetCursorPos(ImVec2(pad, pad - 4));
    ImGui::PushFont(g_title);
    ImGui::PushStyleColor(ImGuiCol_Text, ov_col(OV_ACCENT));  // (the menu's gold: the name's colour on the start pages)
    ImGui::TextUnformatted(txt(total ? phase : "Preparing shaders"));
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::PushFont(g_body);
    ImGui::SetCursorPosX(pad);
    // (the time left: from what this step has done since it began, some of it kept from an earlier try or not)
    static const char *last_phase;
    static float phase_sec;
    static int phase_done, phase_total;
    if (phase != last_phase || total != phase_total || done < phase_done)
        last_phase = phase, phase_sec = sec, phase_done = done, phase_total = total;
    char line[220], when[160];
    int pct = total ? (int)(100.0 * done / total) : 0, s0 = (int)sec, made = done - phase_done;
    float in = sec - phase_sec;
    if (total && in > 3 && made > total / 50) {
        int left = (int)(in / made * (total - done));
        snprintf(when, sizeof when, txt("%d:%02d so far, about %d:%02d left in this step"), s0 / 60, s0 % 60, left / 60, left % 60);
    } else snprintf(when, sizeof when, txt("%d:%02d so far"), s0 / 60, s0 % 60);
    snprintf(line, sizeof line, "%d%%     %d / %d     %s", pct, done, total, when);
    ImGui::TextUnformatted(line);
    ImGui::Dummy(ImVec2(0, 6));
    {   // the bar: a thin gold one on a dark track, as the start pages'
        ImVec2 p(pad, ImGui::GetCursorScreenPos().y);
        float bw = io.DisplaySize.x - 2 * pad, bh = 8, f = total ? (float)done / (float)total : 0;
        dl->AddRectFilled(p, ImVec2(p.x + bw, p.y + bh), ov_col(255, 255, 255, 0.12f));
        if (f > 0) dl->AddRectFilled(p, ImVec2(p.x + bw * f, p.y + bh), ov_col(OV_ACCENT));
        if (work_idle_seconds(f) < 10) {  // (a light along it while the work goes on: setup.mm)
            float t = fmodf(sec, 1.8f) / 1.8f, lw = bw * 0.16f, at = p.x - lw + (bw + 2 * lw) * t;
            ImU32 on = ov_col(255, 255, 255, 0.55f), off = ov_col(255, 255, 255, 0);
            dl->PushClipRect(p, ImVec2(p.x + bw, p.y + bh), true);
            dl->AddRectFilledMultiColor(ImVec2(at - lw * 0.5f, p.y), ImVec2(at, p.y + bh), off, on, on, off);
            dl->AddRectFilledMultiColor(ImVec2(at, p.y), ImVec2(at + lw * 0.5f, p.y + bh), on, off, off, on);
            dl->PopClipRect();
        }
        ImGui::Dummy(ImVec2(bw, bh));
    }
    ImGui::Dummy(ImVec2(0, 8));
    ImGui::PushStyleColor(ImGuiCol_Text, kTextDimV);
    ImGui::SetCursorPosX(pad);
    ImGui::TextUnformatted(txt("Once only: the game starts when this ends."));
    ImGui::SetCursorPosX(pad);
    ImGui::TextUnformatted(txt("Closing this window skips it (stutters while playing)."));
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::End();
    ImGui::Render();
    SDL_SetRenderDrawColor(r, 0, 0, 0, 255);  // (the menu's black)
    SDL_RenderClear(r);
    prep_render(ImGui::GetDrawData());
    ImGui::SetCurrentContext(keep);
}

extern "C" void prep_window_close(void) {
    if (!g_pctx) return;
    ImGuiContext *keep = ImGui::GetCurrentContext();
    ImGui::DestroyContext(g_pctx);
    ImGui::SetCurrentContext(keep == g_pctx ? NULL : keep);
    if (g_font_tex) SDL_DestroyTexture(g_font_tex);
    g_pctx = NULL, g_font_tex = NULL, g_r = NULL, g_body = g_title = NULL;
}
