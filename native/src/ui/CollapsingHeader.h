#pragma once

#include "app/CollapsingHeader.h"
#include "ui/Controls.h"
#include "ui/Layout.h"

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ot::ui {

struct HeaderAction {
    std::wstring label;
    std::string icon;
    bool primary = false;
    bool enabled = true;
    std::function<void()> invoke;
    bool compact = true;
};

struct DetailHeaderData {
    std::wstring label, title, description, metadata;
    std::wstring cover, banner;
    bool cinematic = false, standalone = false;
    std::optional<gfx::Color> tint;
    bool stacked = false;
    bool editable = false;
    std::function<void()> onEdit;
    std::vector<HeaderAction> actions;
};

// Expanded header. Coordinates returned by the geometry accessors are header-local.
class DetailHeader final : public Widget {
public:
    static constexpr float coverSize = 232.f;
    DetailHeader();
    void setData(DetailHeaderData data);
    void setStacked(bool stacked);
    const DetailHeaderData& data() const { return data_; }
    Rect coverSlot() const { return cover_; }
    Rect titleBox() const { return title_; }
    float titleSize() const { return titleText_.style().size; }
    float titleInkWidth() const { return titleInkWidth_; }
    float contentTop() const { return contentTop_; }
    float preferredHeight(float width) override;
    void layout() override;
    void paint(Canvas& c) override;
    Button* actionButton(size_t index) const;
    void setCompactActions(bool compact);
    void setContentOpacity(float opacity);
    void paintCover(Canvas& c, const Rect& bounds) const;
    bool cinematic() const { return data_.cinematic && !data_.stacked; }
    const gfx::Text& titleText() const { return titleText_; }
    const gfx::Text& compactTitle() const { return compactTitle_; }

private:
    void measure(float width);
    DetailHeaderData data_;
    gfx::Text titleText_, compactTitle_, label_, description_, metadata_;
    Rect cover_{}, title_{}, labelRect_{}, descriptionRect_{}, metadataRect_{};
    float contentTop_ = 0, height_ = 0, rowY_ = 0, opacity_ = 1, titleInkWidth_ = 0;
    bool compactActions_ = false;
    std::vector<Button*> actions_;
};

// Owns the scroll page and its sticky overlay. The header and all action widgets
// remain alive while scrolling. Geometry is evaluated at the current frame offset.
class CollapsingHeader final : public Widget {
public:
    CollapsingHeader();
    void setData(DetailHeaderData data);
    void setClientWidth(float width);
    void setColumnHeaderHeight(float height);
    void setDockPainter(std::function<void(Canvas&, Rect)> paint) { dockPaint_ = std::move(paint); invalidate(); }
    void setDockPress(std::function<void(const MouseEvent&)> press) { dockPress_ = std::move(press); }
    ScrollPage& page() { return *page_; }
    DetailHeader& header() { return *header_; }
    const app::collapse::Frame& frame() const { return frame_; }
    Button* compactAction(size_t index) const;
    void layout() override;
    void paint(Canvas& c) override;
    Widget* hitTest(Point p) override;
    bool onWheel(float dy, float dx, const MouseEvent& e) override;

private:
    class Bar;
    void update();
    void paintBar(Canvas& c);
    bool barMouseDown(const MouseEvent& e);
    void barMouseUp(const MouseEvent& e);
    ScrollPage* page_;
    DetailHeader* header_;
    Bar* bar_;
    app::HeaderTintAnimator tint_;
    app::collapse::Frame frame_{};
    app::collapse::Spec spec_{};
    Rect titleHit_{}, coverHit_{};
    float clientWidth_ = 0, columnHeight_ = 0;
    int editTarget_ = 0;
    bool dockPressed_ = false;
    std::function<void(Canvas&, Rect)> dockPaint_;
    std::function<void(const MouseEvent&)> dockPress_;
};

} // namespace ot::ui
