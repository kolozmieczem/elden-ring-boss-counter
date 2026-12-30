// Copyright (c) 2026 kolozmieczem
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Overlay drawing. Coordinates are for 1080p and get scaled.
#pragma once
#include <windows.h>
#include <algorithm>

namespace Gdiplus {
using std::max;
using std::min;
} // namespace Gdiplus

#include <gdiplus.h>
#include "tracker.hpp"

namespace ui {
using namespace Gdiplus;
using std::max;
using std::min;

inline std::wstring W(const std::string &s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), 0, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

inline std::string timeText(ms_t ms, bool longFormat = false) {
    int64_t s = ms / 1000;
    char b[40];
    if (s >= 3600 || longFormat)
        snprintf(b, sizeof b, "%lld:%02lld:%02lld", (long long)(s / 3600), (long long)(s / 60 % 60),
                 (long long)(s % 60));
    else
        snprintf(b, sizeof b, "%lld:%02lld", (long long)(s / 60), (long long)(s % 60));
    return b;
}

inline std::string deathsText(int64_t n) {
    return std::to_string(n) + (n == 1 ? " death" : " deaths");
}

struct Painter {
    Graphics &g;
    FontFamily *f;
    float k;

    enum { L, S, P };

    float width(const std::wstring &t, float r) const {
        StringFormat sf(StringFormat::GenericTypographic());
        sf.SetFormatFlags(sf.GetFormatFlags() | StringFormatFlagsMeasureTrailingSpaces);
        Font c(f, r * k, FontStyleRegular, UnitPixel);
        RectF o;
        g.MeasureString(t.c_str(), (int)t.size(), &c, PointF(0, 0), &sf, &o);
        return o.Width / k;
    }

    void write(const std::wstring &t, float x, float y, float r, Color c, int align = L,
               bool shadow = true) const {
        if (align) {
            float s = width(t, r);
            x -= align == S ? s / 2 : s;
        }
        StringFormat sf(StringFormat::GenericTypographic());
        GraphicsPath p;
        p.AddString(t.c_str(), (int)t.size(), f, FontStyleRegular, r * k, PointF(x * k, y * k), &sf);
        if (shadow) {
            for (int i = 3; i >= 1; i--) {
                Pen o(Color((BYTE)(c.GetA() * 34 / 255), 0, 0, 0), i * 1.6f * k);
                o.SetLineJoin(LineJoinRound);
                g.DrawPath(&o, &p);
            }
        }
        SolidBrush b(c);
        g.FillPath(&b, &p);
    }

    std::wstring ellipsize(const std::wstring &t, float r, float s) const {
        if (width(t, r) <= s) return t;
        std::wstring u = t;
        while (u.size() > 1 && width(u + L"…", r) > s) u.pop_back();
        while (!u.empty() && u.back() == L' ') u.pop_back();
        return u + L"…";
    }

    void rule(float x, float y, float s, float h, Color c, float where) const {
        RectF r(x * k, y * k, s * k, max(1.f, h * k));
        LinearGradientBrush b(RectF(r.X - 1, r.Y, r.Width + 2, r.Height), c, c, LinearGradientModeHorizontal);
        Color z(0, c.GetR(), c.GetG(), c.GetB());
        Color q[] = {z, c, c, z};
        REAL p[] = {0, max(.02f, where - .12f), min(.98f, where + .12f), 1};
        b.SetInterpolationColors(q, p, 4);
        SmoothingMode m = g.GetSmoothingMode();
        g.SetSmoothingMode(SmoothingModeNone);
        g.FillRectangle(&b, r);
        g.SetSmoothingMode(m);
    }

    void shade(float x, float y, float s, float h, int a) const {
        for (int i = 0, n = (int)(h * k); i < n; i++) {
            float v = (i + .5f) / n, w = min(1.f, min(v, 1 - v) * 2.7f);
            w = w * w * (3 - 2 * w);
            RectF r(x * k, y * k + i, s * k, 1);
            LinearGradientBrush b(RectF(r.X - 1, r.Y, r.Width + 2, 1), Color(0, 0, 0, 0), Color(0, 0, 0, 0),
                                  LinearGradientModeHorizontal);
            Color z(0, 6, 5, 4), c((BYTE)(a * w), 6, 5, 4), d((BYTE)(a * w * .55f), 6, 5, 4);
            Color q[] = {z, d, c, c, z};
            REAL p[] = {0, .25f, .58f, .8f, 1};
            b.SetInterpolationColors(q, p, 5);
            g.FillRectangle(&b, r);
        }
    }
};

struct Model {
    std::optional<Card> card;
    int view = 0;
    int64_t deaths = 0;
    ms_t igt = 0;
    bool book = false;
    const Book *k = nullptr;
    std::string character, selected, message;
    bool inGame = false;
};

inline const Color CREAM(255, 233, 224, 203), MUTED(255, 173, 163, 142), GOLD(255, 214, 180, 112),
    BLOOD(255, 176, 48, 38), RULE(210, 176, 146, 88);

inline std::vector<const std::pair<const std::string, Entry> *> sorted(const Book &k) {
    std::vector<const std::pair<const std::string, Entry> *> v;
    for (auto &b : k.bosses) v.push_back(&b);
    std::sort(v.begin(), v.end(), [](auto a, auto b) { return a->second.firstSeen > b->second.firstSeen; });
    return v;
}

inline void drawCard(const Painter &r, const Card &c, bool small, float X, float Y) {
    const float s = 300, x = X - s;
    const bool died = c.state == "death", won = c.state == "win";
    const Color accent = died ? BLOOD : won ? GOLD : RULE;
    std::wstring n = W(c.shortName);
    if (small) {
        std::wstring t = W(timeText(c.time)) + L"   ·   " + W(deathsText(c.deaths));
        r.shade(x, Y - 6, s, 34, 150);
        r.write(t, X - 34, Y, 17, died ? Color(255, 214, 116, 98) : won ? GOLD : CREAM, Painter::P);
        return;
    }
    r.shade(x - 40, Y - 20, s + 62, 118, 178);
    float w = 25;
    while (w > 18 && r.width(n, w) > s - 40) w -= 1;
    n = r.ellipsize(n, w, s - 40);
    r.write(n, X - 34, Y + (25 - w) * .6f, w, won ? GOLD : CREAM, Painter::P);
    r.rule(x - 20, Y + 35, s + 14, died || won ? 1.6f : 1.f, accent, .8f);
    r.write(W(timeText(c.time)), X - 34, Y + 43, 21, died ? MUTED : CREAM, Painter::P);
    std::wstring z = won ? L"felled,  " + W(deathsText(c.deaths)) : W(deathsText(c.deaths));
    r.write(z, X - 110, Y + 45.5f, 18, died ? Color(255, 214, 92, 76) : MUTED, Painter::P);
}

inline void drawBook(const Painter &r, const Model &m, float SW) {
    const float s = 760, h = 640, x = (SW - s) / 2, y = 200;
    {
        RectF q(0, 0, SW * r.k, 1080 * r.k);
        SolidBrush b(Color(120, 0, 0, 0));
        r.g.FillRectangle(&b, q);
    }
    for (int i = 0; i < 26; i++) {
        float o = (float)(26 - i) * 2.2f;
        SolidBrush b(Color(i == 25 ? 170 : 7, 9, 8, 7));
        r.g.FillRectangle(&b, (x - o) * r.k, (y - o * .6f) * r.k, (s + 2 * o) * r.k, (h + 1.2f * o) * r.k);
    }
    r.write(L"Battles Fought", x + s / 2, y + 20, 34, CREAM, Painter::S);
    r.rule(x + 60, y + 72, s - 120, 1.2f, RULE, .5f);
    if (!m.k) {
        r.write(L"Load a character to see their battles.", x + s / 2, y + 280, 21, MUTED, Painter::S);
        return;
    }
    auto v = sorted(*m.k);
    int sel = 0, felled = 0;
    for (size_t i = 0; i < v.size(); i++) {
        if (v[i]->first == m.selected) sel = (int)i;
        felled += v[i]->second.beaten;
    }
    std::string header = m.character + ",  " + timeText(m.igt, true) + " played,  " + deathsText(m.deaths);
    r.write(r.ellipsize(W(header), 19, s - 80), x + s / 2, y + 84, 19, MUTED, Painter::S);
    const int ROWS = 10;
    int from = std::clamp(sel - ROWS / 2, 0, max(0, (int)v.size() - ROWS));
    if (v.empty()) r.write(L"Your first boss still awaits.", x + s / 2, y + 290, 21, MUTED, Painter::S);
    for (int i = from; i < (int)v.size() && i < from + ROWS; i++) {
        auto &b = v[i]->second;
        const float Y = y + 128 + (i - from) * 43.f;
        const bool t = i == sel;
        if (t) {
            r.rule(x + 20, Y, s - 40, 40, Color(62, 196, 160, 92), .35f);
            r.rule(x + 20, Y, s - 40, 1, Color(150, 196, 160, 92), .35f);
            r.rule(x + 20, Y + 39, s - 40, 1, Color(150, 196, 160, 92), .35f);
        }
        std::string n = b.label;
        const int before = (int)b.earlier.size();
        std::wstring suffix = before ? L"  ×" + std::to_wstring(before + 1) : L"";
        r.write(r.ellipsize(W(n), 20, 380 - r.width(suffix, 17)) + suffix, x + 44, Y + 8, 20,
                b.beaten ? CREAM : MUTED);
        r.write(W(deathsText(b.deaths)), x + 530, Y + 9, 18, b.deaths ? Color(255, 205, 106, 88) : MUTED,
                Painter::P);
        r.write(W(timeText(b.time)), x + 616, Y + 9, 18, CREAM, Painter::P);
        r.write(b.beaten ? L"felled" : L"unbeaten", x + s - 42, Y + 9, 18, b.beaten ? GOLD : MUTED,
                Painter::P);
    }
    r.rule(x + 60, y + h - 74, s - 120, 1, RULE, .5f);
    r.write(W(v.empty() ? "" : std::to_string(felled) + " felled of " + std::to_string(v.size()) + " faced"),
            x + s / 2, y + h - 62, 18, CREAM, Painter::S);
    r.write(L"PgUp / PgDn select     Home / End deaths − / +     Insert toggle felled     F7 close",
            x + s / 2, y + h - 34, 15, MUTED, Painter::S);
}

inline void draw(Graphics &g, FontFamily *f, int w, int h, const Model &m) {
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAlias);
    Painter r{g, f, max(.4f, h / 1080.f)};
    const float SW = w / r.k, X = SW - 22, Y = 40;
    if (m.book) {
        drawBook(r, m, SW);
        return;
    }
    if (!m.message.empty()) {
        r.shade(X - 380, Y - 8, 390, 40, 170);
        r.write(W(m.message), X - 34, Y, 18, CREAM, Painter::P);
        return;
    }
    if (m.view == 2 || !m.inGame) return;
    if (m.card) {
        drawCard(r, *m.card, m.view == 1, X, Y);
        return;
    }
    if (m.view == 0) {
        std::wstring t = W(timeText(m.igt, true)) + L"   ·   " + W(deathsText(m.deaths));
        r.shade(X - 280, Y - 6, 290, 34, 120);
        r.write(t, X - 34, Y, 17, Color(225, 205, 196, 174), Painter::P);
    }
}
} // namespace ui
