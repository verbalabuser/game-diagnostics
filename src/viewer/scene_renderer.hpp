#ifndef GD_VIEWER_SCENE_RENDERER_HPP
#define GD_VIEWER_SCENE_RENDERER_HPP

// Direct2D drawing of the simulation viewport: ground grid, entity
// wireframes, and annotation layers (boxes, health bars, labels). All
// geometry comes from gd::view (unit-tested); this file only draws.

#include <d2d1.h>
#include <dwrite.h>

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "scene_view.hpp"
#include "targeting.hpp"

namespace gd::viewer {

struct ViewOptions {
    bool boxes = true;         // F1
    bool labels = true;        // F2
    bool health = true;        // F3
    std::uint16_t team = 0;    // F4: 0 = all, otherwise only this team
    float label_range = 150.0f;
};

inline D2D1_COLOR_F team_color(std::uint16_t team, float alpha = 1.0f) {
    switch (team) {
    case 1: return D2D1::ColorF(0.96f, 0.38f, 0.36f, alpha);
    case 2: return D2D1::ColorF(0.36f, 0.62f, 0.98f, alpha);
    default: return D2D1::ColorF(0.80f, 0.80f, 0.80f, alpha);
    }
}

class SceneRenderer {
public:
    // Draws into `viewport` (DIPs). The caller owns BeginDraw/EndDraw.
    static void draw(ID2D1RenderTarget* target, ID2D1SolidColorBrush* brush, IDWriteTextFormat* label_format,
                     const view::RenderFrame& frame, const view::Viewport& viewport, const ViewOptions& options,
                     float arena_half_extent) {
        const D2D1_RECT_F clip = D2D1::RectF(viewport.x, viewport.y, viewport.x + viewport.width,
                                             viewport.y + viewport.height);
        brush->SetColor(D2D1::ColorF(0.10f, 0.11f, 0.13f));
        target->FillRectangle(clip, brush);
        target->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        draw_grid(target, brush, frame, viewport, arena_half_extent);

        for (const view::RenderEntity& e : frame.entities) {  // far to near
            if (options.team != 0 && e.team != options.team) continue;
            draw_wireframe(target, brush, frame, viewport, e);
        }
        // Annotations near to far, so the closest entities win label space.
        std::vector<D2D1_RECT_F> placed_labels;
        placed_labels.reserve(frame.entities.size());
        for (auto it = frame.entities.rbegin(); it != frame.entities.rend(); ++it) {
            const view::RenderEntity& e = *it;
            if (options.team != 0 && e.team != options.team) continue;
            const auto rect = view::project_box(e.center, e.dimensions, frame.view_projection, viewport);
            if (!rect) continue;
            const D2D1_RECT_F r = D2D1::RectF(rect->left, rect->top, rect->right, rect->bottom);
            if (options.boxes) {
                brush->SetColor(team_color(e.team));
                target->DrawRectangle(r, brush, 1.5f);
            }
            if (options.health) draw_health(target, brush, r, e);
            if (options.labels && e.distance <= options.label_range) {
                draw_label(target, brush, label_format, r, e, placed_labels);
            }
        }

        target->PopAxisAlignedClip();
        brush->SetColor(D2D1::ColorF(0.24f, 0.27f, 0.32f));
        target->DrawRectangle(clip, brush, 1.0f);
    }

    // Virtual reticle (always) and, with `debug`, the targeting layer: the
    // FOV cone's screen circle, candidate vectors, the selected target, the
    // angular error, and the reticle's recent path.
    static void draw_targeting(ID2D1RenderTarget* target, ID2D1SolidColorBrush* brush, IDWriteTextFormat* label_format,
                               const view::RenderFrame& frame, const view::Viewport& viewport,
                               const target::Selection& selection, const target::ReticleSmoother& reticle,
                               const target::Config& config, bool debug) {
        const D2D1_RECT_F clip = D2D1::RectF(viewport.x, viewport.y, viewport.x + viewport.width,
                                             viewport.y + viewport.height);
        target->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        const auto screen = [&](target::Vec2 ndc) {
            const view::ScreenPoint p = view::ndc_to_screen(ndc.x, ndc.y, 0.0f, viewport);
            return D2D1::Point2F(p.x, p.y);
        };
        const D2D1_POINT_2F centre = screen({0.0f, 0.0f});

        if (debug) {
            // A cone around the view axis projects to a circle about the centre:
            // radius = tan(half_angle) * y_scale * height / 2.
            const float radius = std::tan(config.half_angle) * frame.projection[5] * viewport.height * 0.5f;
            brush->SetColor(D2D1::ColorF(0.98f, 0.85f, 0.30f, 0.55f));
            target->DrawEllipse(D2D1::Ellipse(centre, radius, radius), brush, 1.0f);

            for (const target::Candidate& c : selection.candidates) {
                const auto ndc = target::to_ndc(c.aim_point, frame.view_projection);
                if (!ndc) continue;
                const bool chosen = selection.target && selection.target->id == c.id;
                brush->SetColor(chosen ? D2D1::ColorF(0.98f, 0.85f, 0.30f, 0.95f)
                                       : D2D1::ColorF(0.75f, 0.78f, 0.84f, 0.45f));
                target->DrawLine(centre, screen(*ndc), brush, chosen ? 1.5f : 1.0f);
            }

            const std::vector<target::Vec2> trail = reticle.trail();
            for (std::size_t i = 1; i < trail.size(); ++i) {
                const float age = static_cast<float>(i) / static_cast<float>(trail.size());
                brush->SetColor(D2D1::ColorF(0.40f, 0.95f, 0.85f, 0.15f + 0.6f * age));
                target->DrawLine(screen(trail[i - 1]), screen(trail[i]), brush, 1.5f);
            }

            if (selection.target) {
                const auto ndc = target::to_ndc(selection.target->aim_point, frame.view_projection);
                if (ndc) {
                    const D2D1_POINT_2F p = screen(*ndc);
                    brush->SetColor(D2D1::ColorF(0.98f, 0.85f, 0.30f));
                    target->DrawEllipse(D2D1::Ellipse(p, 14.0f, 14.0f), brush, 2.0f);
                    char text[64];
                    std::snprintf(text, sizeof(text), "%.1f deg  %.0f m",
                                  static_cast<double>(selection.target->angle * 57.29578f),
                                  static_cast<double>(selection.target->distance));
                    const std::wstring label(text, text + std::char_traits<char>::length(text));
                    target->DrawText(label.c_str(), static_cast<UINT32>(label.size()), label_format,
                                     D2D1::RectF(p.x - 80.0f, p.y + 16.0f, p.x + 80.0f, p.y + 34.0f), brush);
                }
            }
        }

        // Reticle: ring with a cross, drawn at the smoothed position.
        const D2D1_POINT_2F r = screen(reticle.position());
        brush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.55f));
        target->DrawEllipse(D2D1::Ellipse(r, 9.0f, 9.0f), brush, 3.0f);
        brush->SetColor(D2D1::ColorF(0.40f, 0.95f, 0.85f));
        target->DrawEllipse(D2D1::Ellipse(r, 9.0f, 9.0f), brush, 1.5f);
        target->DrawLine(D2D1::Point2F(r.x - 15.0f, r.y), D2D1::Point2F(r.x - 5.0f, r.y), brush, 1.5f);
        target->DrawLine(D2D1::Point2F(r.x + 5.0f, r.y), D2D1::Point2F(r.x + 15.0f, r.y), brush, 1.5f);
        target->DrawLine(D2D1::Point2F(r.x, r.y - 15.0f), D2D1::Point2F(r.x, r.y - 5.0f), brush, 1.5f);
        target->DrawLine(D2D1::Point2F(r.x, r.y + 5.0f), D2D1::Point2F(r.x, r.y + 15.0f), brush, 1.5f);

        target->PopAxisAlignedClip();
    }

private:
    static void line(ID2D1RenderTarget* target, ID2D1SolidColorBrush* brush, const view::RenderFrame& frame,
                     const view::Viewport& viewport, math::Vec3 a, math::Vec3 b, float width) {
        const auto s = view::project_segment(a, b, frame.view_projection, viewport);
        if (s) target->DrawLine(D2D1::Point2F(s->x0, s->y0), D2D1::Point2F(s->x1, s->y1), brush, width);
    }

    static void draw_grid(ID2D1RenderTarget* target, ID2D1SolidColorBrush* brush, const view::RenderFrame& frame,
                          const view::Viewport& viewport, float half) {
        constexpr float step = 10.0f;
        brush->SetColor(D2D1::ColorF(0.22f, 0.24f, 0.28f));
        for (float v = -half; v <= half + 0.01f; v += step) {
            line(target, brush, frame, viewport, {v, 0.0f, -half}, {v, 0.0f, half}, 1.0f);
            line(target, brush, frame, viewport, {-half, 0.0f, v}, {half, 0.0f, v}, 1.0f);
        }
        brush->SetColor(D2D1::ColorF(0.42f, 0.46f, 0.52f));
        line(target, brush, frame, viewport, {-half, 0.0f, -half}, {half, 0.0f, -half}, 2.0f);
        line(target, brush, frame, viewport, {half, 0.0f, -half}, {half, 0.0f, half}, 2.0f);
        line(target, brush, frame, viewport, {half, 0.0f, half}, {-half, 0.0f, half}, 2.0f);
        line(target, brush, frame, viewport, {-half, 0.0f, half}, {-half, 0.0f, -half}, 2.0f);
    }

    static void draw_wireframe(ID2D1RenderTarget* target, ID2D1SolidColorBrush* brush,
                               const view::RenderFrame& frame, const view::Viewport& viewport,
                               const view::RenderEntity& e) {
        const auto corners = view::box_corners(e.center, e.dimensions);
        brush->SetColor(team_color(e.team, 0.45f));
        for (const auto& edge : view::kBoxEdges) {
            line(target, brush, frame, viewport, corners[static_cast<std::size_t>(edge[0])],
                 corners[static_cast<std::size_t>(edge[1])], 1.0f);
        }
    }

    static void draw_health(ID2D1RenderTarget* target, ID2D1SolidColorBrush* brush, const D2D1_RECT_F& r,
                            const view::RenderEntity& e) {
        const float fraction = e.max_health > 0.0f ? e.health / e.max_health : 0.0f;
        const float left = r.left - 6.0f, right = r.left - 3.0f;
        brush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.6f));
        target->FillRectangle(D2D1::RectF(left, r.top, right, r.bottom), brush);
        const float top = r.bottom - (r.bottom - r.top) * fraction;
        brush->SetColor(D2D1::ColorF(1.0f - fraction * 0.7f, 0.25f + fraction * 0.6f, 0.25f));
        target->FillRectangle(D2D1::RectF(left, top, right, r.bottom), brush);
    }

    // Skips the label if it would overlap one already placed (nearer entity).
    static void draw_label(ID2D1RenderTarget* target, ID2D1SolidColorBrush* brush, IDWriteTextFormat* format,
                           const D2D1_RECT_F& r, const view::RenderEntity& e, std::vector<D2D1_RECT_F>& placed) {
        char text[64];
        std::snprintf(text, sizeof(text), "%s  %.0f m", e.name.c_str(), static_cast<double>(e.distance));
        const std::wstring label(text, text + std::char_traits<char>::length(text));
        const float centre = (r.left + r.right) * 0.5f;
        const float half_width = 6.0f + 3.6f * static_cast<float>(label.size());  // ~12 px Segoe UI, with padding
        const D2D1_RECT_F box = D2D1::RectF(centre - 80.0f, r.top - 18.0f, centre + 80.0f, r.top - 2.0f);
        const D2D1_RECT_F footprint = D2D1::RectF(centre - half_width, box.top, centre + half_width, box.bottom);
        for (const D2D1_RECT_F& other : placed) {
            if (footprint.left < other.right && footprint.right > other.left && footprint.top < other.bottom &&
                footprint.bottom > other.top) {
                return;
            }
        }
        placed.push_back(footprint);
        brush->SetColor(D2D1::ColorF(0.90f, 0.92f, 0.95f));
        target->DrawText(label.c_str(), static_cast<UINT32>(label.size()), format, box, brush,
                         D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
};

}  // namespace gd::viewer

#endif
